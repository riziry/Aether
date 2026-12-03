// SPDX-License-Identifier: GPL-3.0-or-later
//
// AETHER Setup: a self-contained Windows installer (Win32 only, statically linked, no other files needed).
// One executable does three jobs:
//   setup.exe --pack <folder> <out.exe>             append <folder> as a compressed payload to a copy of itself
//   AETHER-Setup-x.y.z.exe [/S] [/D=<dir>] [/NODESKTOP] [/NOSTARTMENU]   install: wizard, or silent with /S
//   <install dir>\uninstall.exe [/S]                 uninstall (a payload-free copy of this program)
//
// It installs per user (%LOCALAPPDATA%\Programs\AETHER by default), so no administrator rights are needed:
// files, a Start menu and optional desktop shortcut, and an entry under Settings > Apps for uninstalling.
// The user's own data (%LOCALAPPDATA%\AETHER: sessions, library, logs) is never touched.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00  // Windows 10: Aero wizard, known folders
#define WINVER 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <compressapi.h>
#include <prsht.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <memory>
#include <cwchar>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "resource.h"

// Documented Windows SDK values that this MinGW's prsht.h does not define.
#ifndef PSH_AEROWIZARD
#define PSH_AEROWIZARD 0x00004000
#endif
#ifndef PSM_SETNEXTTEXT
#define PSM_SETNEXTTEXT (WM_USER + 137)
#endif
#ifndef PropSheet_SetNextText
#define PropSheet_SetNextText(hDlg, text) SendMessageW(hDlg, PSM_SETNEXTTEXT, 0, reinterpret_cast<LPARAM>(text))
#endif

namespace fs = std::filesystem;

namespace {

constexpr const wchar_t* kVersion = L"1.0.0";
constexpr const wchar_t* kProduct = L"AETHER";
constexpr const wchar_t* kExe = L"Aether.exe";
constexpr const wchar_t* kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AETHER";
constexpr const wchar_t* kSetupKey = L"Software\\AETHER\\Setup";
constexpr const wchar_t* kInstallLog = L"uninstall.dat";  // the files this install wrote, one per line
constexpr char kMagic[8] = {'A', 'E', 'T', 'H', 'P', 'K', 'G', '1'};
constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_DONE = WM_APP + 2;

#pragma pack(push, 1)
struct Footer {
    std::uint64_t payloadOffset;
    std::uint32_t fileCount;
    std::uint64_t totalBytes;  // uncompressed
    char magic[8];
};
#pragma pack(pop)

// ------------------------------------------------------------------------------------------- language
struct Texts {
    const wchar_t *caption, *welcomeTitle, *welcome, *licenseTitle, *licenseIntro, *accept, *decline, *folderTitle, *folderIntro,
        *browse, *space, *optionsTitle, *optionsIntro, *desktop, *startMenu, *ready, *install, *installingTitle, *installing,
        *finishTitle, *finish, *launch, *quit, *errWrite, *errNoPayload, *uninstallTitle, *uninstallAsk, *uninstallDone,
        *uninstallRunning, *pickFolder;
};
const Texts kEnglish{
    L"AETHER Setup",
    L"Welcome to AETHER",
    L"This will install AETHER %s on your computer.\n\n"
    L"AETHER is an acoustic measurement program: real-time analyser, transfer function, impulse response, "
    L"SPL meters and logging, and a signal generator.\n\n"
    L"No administrator rights are needed. Your own sessions and measurement data are never changed.\n\n"
    L"Click Next to continue.",
    L"License",
    L"Please read the license. AETHER is free software.",
    L"I accept the license",
    L"I do not accept the license",
    L"Install location",
    L"AETHER will be installed in this folder. To use another folder, click Browse.",
    L"Browse…",
    L"Space needed: %llu MB.   Free on this drive: %llu MB.",
    L"Shortcuts",
    L"Choose where AETHER can be started from:",
    L"Create a desktop shortcut",
    L"Add AETHER to the Start menu",
    L"Setup is ready. Click Install to copy the files.\n\nFolder:\n%s",
    L"&Install",
    L"Installing",
    L"Installing AETHER, please wait…",
    L"AETHER is installed",
    L"AETHER %s has been installed.\n\n"
    L"Start it from the Start menu or the desktop shortcut. To remove it later, use Settings > Apps.\n\n"
    L"Tip: press F1 in AETHER, or click Guide, for the user guide and tutorials.",
    L"Start AETHER now",
    L"Do you want to stop AETHER Setup?",
    L"Could not write\n%s\n\nIf AETHER is running, close it, then click Retry.",
    L"This setup file is damaged or incomplete. Please download it again.",
    L"Uninstall AETHER",
    L"Remove AETHER from this computer?\n\nYour sessions, traces and logs in %s are kept.",
    L"AETHER has been removed.",
    L"AETHER is still running. Close it, then click Retry.",
    L"Choose the folder for AETHER",
};
const Texts kIndonesian{
    L"Instalasi AETHER",
    L"Selamat datang di AETHER",
    L"Program ini akan memasang AETHER %s di komputermu.\n\n"
    L"AETHER adalah program pengukuran akustik: real-time analyser, transfer function, impulse response, "
    L"meter dan log SPL, serta signal generator.\n\n"
    L"Tidak perlu hak administrator. Session dan data pengukuranmu tidak akan diubah.\n\n"
    L"Klik Next untuk melanjutkan.",
    L"Lisensi",
    L"Silakan baca lisensinya. AETHER adalah software bebas (free software).",
    L"Saya menerima lisensi ini",
    L"Saya tidak menerima lisensi ini",
    L"Lokasi instalasi",
    L"AETHER akan dipasang di folder ini. Untuk memakai folder lain, klik Browse.",
    L"Browse…",
    L"Ruang yang dibutuhkan: %llu MB.   Ruang kosong di drive ini: %llu MB.",
    L"Shortcut",
    L"Pilih dari mana AETHER bisa dibuka:",
    L"Buat shortcut di desktop",
    L"Tambahkan AETHER ke Start menu",
    L"Instalasi siap. Klik Install untuk menyalin file.\n\nFolder:\n%s",
    L"&Install",
    L"Memasang",
    L"Sedang memasang AETHER, mohon tunggu…",
    L"AETHER sudah terpasang",
    L"AETHER %s sudah terpasang.\n\n"
    L"Buka dari Start menu atau shortcut di desktop. Untuk menghapusnya nanti, pakai Settings > Apps.\n\n"
    L"Tips: tekan F1 di AETHER, atau klik Guide, untuk panduan dan tutorial.",
    L"Buka AETHER sekarang",
    L"Hentikan instalasi AETHER?",
    L"Tidak bisa menulis\n%s\n\nKalau AETHER sedang terbuka, tutup dulu, lalu klik Retry.",
    L"File instalasi ini rusak atau tidak lengkap. Silakan unduh ulang.",
    L"Hapus AETHER",
    L"Hapus AETHER dari komputer ini?\n\nSession, trace dan log-mu di %s tetap disimpan.",
    L"AETHER sudah dihapus.",
    L"AETHER masih terbuka. Tutup dulu, lalu klik Retry.",
    L"Pilih folder untuk AETHER",
};
const Texts* T = &kEnglish;

std::wstring format(const wchar_t* fmt, ...) {
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    return buf;
}

// ------------------------------------------------------------------------------------------- helpers
std::wstring knownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

std::wstring selfPath() {
    std::wstring s(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, s.data(), static_cast<DWORD>(s.size()));
        if (n < s.size()) {
            s.resize(n);
            return s;
        }
        s.resize(s.size() * 2);
    }
}

std::wstring regRead(const wchar_t* key, const wchar_t* name) {
    wchar_t buf[2048];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) return buf;
    return {};
}

void regWrite(HKEY k, const wchar_t* name, const std::wstring& v) {
    RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t)));
}

void regWrite(HKEY k, const wchar_t* name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v)); }

std::wstring defaultInstallDir() {
    const std::wstring previous = regRead(kSetupKey, L"InstallDir");
    if (!previous.empty()) return previous;
    std::wstring base = knownFolder(FOLDERID_UserProgramFiles);  // %LOCALAPPDATA%\Programs
    if (base.empty()) base = knownFolder(FOLDERID_LocalAppData) + L"\\Programs";
    return base + L"\\AETHER";
}

std::wstring userDataDir() { return knownFolder(FOLDERID_LocalAppData) + L"\\AETHER"; }

bool createShortcut(const std::wstring& link, const std::wstring& target, const std::wstring& dir, const std::wstring& description) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&sl)))) return false;
    sl->SetPath(target.c_str());
    sl->SetWorkingDirectory(dir.c_str());
    sl->SetDescription(description.c_str());
    sl->SetIconLocation(target.c_str(), 0);
    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf)))) {
        ok = SUCCEEDED(pf->Save(link.c_str(), TRUE));
        pf->Release();
    }
    sl->Release();
    return ok;
}

std::wstring startMenuLink() { return knownFolder(FOLDERID_Programs) + L"\\AETHER.lnk"; }
std::wstring desktopLink() { return knownFolder(FOLDERID_Desktop) + L"\\AETHER.lnk"; }

// ------------------------------------------------------------------------------------------- payload
struct Payload {
    HANDLE file = INVALID_HANDLE_VALUE;
    Footer footer{};
    ~Payload() {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    bool open(const std::wstring& path) {
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        GetFileSizeEx(file, &size);
        if (size.QuadPart < static_cast<LONGLONG>(sizeof(Footer))) return false;
        LARGE_INTEGER pos;
        pos.QuadPart = size.QuadPart - static_cast<LONGLONG>(sizeof(Footer));
        DWORD got = 0;
        if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) || !ReadFile(file, &footer, sizeof(footer), &got, nullptr) || got != sizeof(footer))
            return false;
        if (std::memcmp(footer.magic, kMagic, sizeof(kMagic)) != 0) return false;
        pos.QuadPart = static_cast<LONGLONG>(footer.payloadOffset);
        return SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) != 0;
    }
    bool read(void* dst, std::size_t n) {
        auto* p = static_cast<char*>(dst);
        while (n > 0) {
            DWORD got = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(n, 1u << 30));
            if (!ReadFile(file, p, chunk, &got, nullptr) || got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    }
};

bool hasPayload() {
    Payload p;
    return p.open(selfPath());
}

bool writeWhole(const std::wstring& path, const void* data, std::size_t n) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const auto* p = static_cast<const char*>(data);
    bool ok = true;
    while (n > 0 && ok) {
        DWORD put = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(n, 1u << 30));
        ok = WriteFile(h, p, chunk, &put, nullptr) && put == chunk;
        p += chunk;
        n -= chunk;
    }
    CloseHandle(h);
    return ok;
}

// --pack <folder> <out.exe>: this executable (without payload) + every file of <folder>, LZMS-compressed.
int pack(const std::wstring& folder, const std::wstring& out) {
    std::vector<fs::path> files;
    for (const auto& e : fs::recursive_directory_iterator(folder))
        if (e.is_regular_file()) files.push_back(e.path());
    const std::wstring self = selfPath();
    if (!CopyFileW(self.c_str(), out.c_str(), FALSE)) return 2;
    HANDLE h = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 3;
    LARGE_INTEGER end{};
    SetFilePointerEx(h, LARGE_INTEGER{}, &end, FILE_END);
    COMPRESSOR_HANDLE comp = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &comp)) return 4;
    auto put = [&](const void* d, std::size_t n) {
        DWORD w = 0;
        return WriteFile(h, d, static_cast<DWORD>(n), &w, nullptr) && w == n;
    };
    Footer f{};
    f.payloadOffset = static_cast<std::uint64_t>(end.QuadPart);
    std::uint64_t packed = 0;
    for (const auto& file : files) {
        const std::wstring rel = fs::relative(file, folder).wstring();
        HANDLE in = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (in == INVALID_HANDLE_VALUE) return 5;
        LARGE_INTEGER sz{};
        GetFileSizeEx(in, &sz);
        std::vector<char> data(static_cast<std::size_t>(sz.QuadPart));
        DWORD got = 0;
        if (!data.empty() && (!ReadFile(in, data.data(), static_cast<DWORD>(data.size()), &got, nullptr) || got != data.size())) return 6;
        CloseHandle(in);
        std::vector<char> c;
        std::uint8_t method = 0;
        if (!data.empty()) {
            SIZE_T need = 0;
            Compress(comp, data.data(), data.size(), nullptr, 0, &need);
            c.resize(need);
            SIZE_T csize = 0;
            if (Compress(comp, data.data(), data.size(), c.data(), c.size(), &csize) && csize < data.size()) {
                c.resize(csize);
                method = 1;
            } else {
                c = data;  // incompressible: stored
            }
        }
        const std::uint32_t nameBytes = static_cast<std::uint32_t>(rel.size() * sizeof(wchar_t));
        const std::uint64_t original = data.size(), stored = c.size();
        if (!put(&nameBytes, 4) || !put(rel.data(), nameBytes) || !put(&original, 8) || !put(&stored, 8) || !put(&method, 1) ||
            (!c.empty() && !put(c.data(), c.size())))
            return 7;
        f.totalBytes += original;
        packed += stored;
        ++f.fileCount;
    }
    std::memcpy(f.magic, kMagic, sizeof(kMagic));
    put(&f, sizeof(f));
    CloseCompressor(comp);
    CloseHandle(h);
    wprintf(L"packed %u files, %llu MB -> %llu MB\n", f.fileCount, f.totalBytes >> 20, packed >> 20);
    return 0;
}

// ------------------------------------------------------------------------------------------- install
struct Options {
    std::wstring dir;
    bool desktop = true;
    bool startMenu = true;
};

using ProgressFn = void (*)(void* ctx, int permille, const std::wstring& file);

// Removes the files listed in an earlier install's log (an upgrade then leaves nothing stale behind).
void removeLogged(const std::wstring& dir) {
    const std::wstring log = dir + L"\\" + kInstallLog;
    HANDLE h = CreateFileW(log.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    std::wstring text(static_cast<std::size_t>(sz.QuadPart / sizeof(wchar_t)), L'\0');
    DWORD got = 0;
    ReadFile(h, text.data(), static_cast<DWORD>(sz.QuadPart), &got, nullptr);
    CloseHandle(h);
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t endPos = text.find(L'\n', start);
        if (endPos == std::wstring::npos) endPos = text.size();
        const std::wstring rel = text.substr(start, endPos - start);
        if (!rel.empty() && rel.find(L"..") == std::wstring::npos) DeleteFileW((dir + L"\\" + rel).c_str());
        start = endPos + 1;
    }
    DeleteFileW(log.c_str());
}

void removeEmptyDirs(const std::wstring& dir) {
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (const auto& e : fs::recursive_directory_iterator(dir, ec))
        if (e.is_directory()) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b) { return a.native().size() > b.native().size(); });
    for (const auto& d : dirs) RemoveDirectoryW(d.c_str());
    RemoveDirectoryW(dir.c_str());
}

// Returns "" on success, else the path that could not be written (or a reason).
std::wstring install(const Options& o, ProgressFn progress, void* ctx, std::atomic<bool>* cancel = nullptr) {
    Payload p;
    if (!p.open(selfPath())) return T->errNoPayload;
    std::error_code ec;
    fs::create_directories(o.dir, ec);
    removeLogged(o.dir);
    DECOMPRESSOR_HANDLE dec = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &dec)) return L"decompressor";
    std::wstring log;
    std::uint64_t done = 0;
    for (std::uint32_t i = 0; i < p.footer.fileCount; ++i) {
        if (cancel && *cancel) break;
        std::uint32_t nameBytes = 0;
        std::uint64_t original = 0, stored = 0;
        std::uint8_t method = 0;
        if (!p.read(&nameBytes, 4) || nameBytes > 4096) return T->errNoPayload;
        std::wstring rel(nameBytes / sizeof(wchar_t), L'\0');
        if (!p.read(rel.data(), nameBytes) || !p.read(&original, 8) || !p.read(&stored, 8) || !p.read(&method, 1)) return T->errNoPayload;
        std::vector<char> c(static_cast<std::size_t>(stored));
        if (!c.empty() && !p.read(c.data(), c.size())) return T->errNoPayload;
        std::vector<char> data;
        if (method == 1) {
            data.resize(static_cast<std::size_t>(original));
            SIZE_T out = 0;
            if (!Decompress(dec, c.data(), c.size(), data.data(), data.size(), &out) || out != original) return T->errNoPayload;
        } else {
            data = std::move(c);
        }
        const std::wstring target = o.dir + L"\\" + rel;
        fs::create_directories(fs::path(target).parent_path(), ec);
        if (progress) progress(ctx, static_cast<int>(1000.0 * static_cast<double>(done) / static_cast<double>(std::max<std::uint64_t>(1, p.footer.totalBytes))), rel);
        if (!writeWhole(target, data.data(), data.size())) {
            CloseDecompressor(dec);
            return target;
        }
        log += rel + L"\n";
        done += original;
    }
    CloseDecompressor(dec);
    // The uninstaller: this program without its payload.
    {
        std::vector<char> stub(static_cast<std::size_t>(p.footer.payloadOffset));
        LARGE_INTEGER zero{};
        SetFilePointerEx(p.file, zero, nullptr, FILE_BEGIN);
        if (!p.read(stub.data(), stub.size()) || !writeWhole(o.dir + L"\\uninstall.exe", stub.data(), stub.size())) return o.dir + L"\\uninstall.exe";
    }
    writeWhole(o.dir + L"\\" + kInstallLog, log.data(), log.size() * sizeof(wchar_t));
    const std::wstring exe = o.dir + L"\\" + kExe;
    const std::wstring description = L"AETHER acoustic measurement";
    if (o.startMenu) createShortcut(startMenuLink(), exe, o.dir, description);
    else DeleteFileW(startMenuLink().c_str());
    if (o.desktop) createShortcut(desktopLink(), exe, o.dir, description);
    else DeleteFileW(desktopLink().c_str());
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        regWrite(k, L"DisplayName", std::wstring(L"AETHER ") + kVersion);
        regWrite(k, L"DisplayVersion", kVersion);
        regWrite(k, L"Publisher", L"AETHER project");
        regWrite(k, L"DisplayIcon", exe);
        regWrite(k, L"InstallLocation", o.dir);
        regWrite(k, L"UninstallString", L"\"" + o.dir + L"\\uninstall.exe\"");
        regWrite(k, L"QuietUninstallString", L"\"" + o.dir + L"\\uninstall.exe\" /S");
        regWrite(k, L"URLInfoAbout", L"https://github.com/riziry/Aether");
        regWrite(k, L"EstimatedSize", static_cast<DWORD>(p.footer.totalBytes / 1024));
        regWrite(k, L"NoModify", 1);
        regWrite(k, L"NoRepair", 1);
        RegCloseKey(k);
    }
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSetupKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        regWrite(k, L"InstallDir", o.dir);
        regWrite(k, L"Version", kVersion);
        RegCloseKey(k);
    }
    if (progress) progress(ctx, 1000, L"");
    return {};
}

// ------------------------------------------------------------------------------------------- uninstall
bool fileInUse(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return false;
}

int uninstallFrom(const std::wstring& dir, bool silent) {
    while (fileInUse(dir + L"\\" + kExe)) {
        if (silent || MessageBoxW(nullptr, T->uninstallRunning, T->uninstallTitle, MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY) return 2;
    }
    removeLogged(dir);
    for (int i = 0; i < 50 && !DeleteFileW((dir + L"\\uninstall.exe").c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND; ++i) Sleep(100);
    removeEmptyDirs(dir);
    DeleteFileW(startMenuLink().c_str());
    DeleteFileW(desktopLink().c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, kSetupKey);
    if (!silent) MessageBoxW(nullptr, T->uninstallDone, T->uninstallTitle, MB_OK | MB_ICONINFORMATION);
    return 0;
}

// Run from the install folder: confirm, then continue from a temporary copy so the folder (and this
// uninstall.exe) can be removed. The copy deletes itself when it is done.
int uninstall(bool silent) {
    const std::wstring self = selfPath();
    const std::wstring dir = fs::path(self).parent_path().wstring();
    if (!silent && MessageBoxW(nullptr, format(T->uninstallAsk, userDataDir().c_str()).c_str(), T->uninstallTitle, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 1;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring copy = std::wstring(tmp) + L"aether-uninstall-" + std::to_wstring(GetCurrentProcessId()) + L".exe";
    if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) return uninstallFrom(dir, silent);  // fall back: leaves uninstall.exe
    std::wstring cmd = L"\"" + copy + L"\" /UNINSTALL-RUN \"" + dir + L"\"" + (silent ? L" /S" : L"");
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(copy.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return uninstallFrom(dir, silent);
    if (silent) {  // callers of a silent uninstall expect it to be finished when this process ends
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return static_cast<int>(code);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return 0;
}

// A few seconds after this process ends: delete this temporary copy and, if the original uninstall.exe was
// still running when its folder was cleaned (a silent uninstall waits for us), that file and the folder too.
void deleteSelfLater(const std::wstring& dir) {
    const std::wstring self = selfPath();
    std::wstring cmd = L"cmd.exe /c ping -n 3 127.0.0.1 >nul & del /f /q \"" + self + L"\"";
    if (!dir.empty() && fs::exists(dir + L"\\uninstall.exe"))
        cmd += L" & del /f /q \"" + dir + L"\\uninstall.exe\" & rmdir \"" + dir + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

// ------------------------------------------------------------------------------------------- wizard
struct Wizard {
    Options opt;
    std::uint64_t totalBytes = 0;
    bool accepted = false;
    bool installing = false;
    bool installed = false;
    HWND progressPage = nullptr;
    std::thread worker;
    std::atomic<bool> cancel{false};
};
Wizard W;

void setText(HWND page, int id, const std::wstring& s) { SetDlgItemTextW(page, id, s.c_str()); }

INT_PTR CALLBACK welcomeProc(HWND h, UINT m, WPARAM, LPARAM l) {
    if (m == WM_INITDIALOG) setText(h, IDC_TEXT1, format(T->welcome, kVersion));
    if (m == WM_NOTIFY && reinterpret_cast<NMHDR*>(l)->code == PSN_SETACTIVE) PropSheet_SetWizButtons(GetParent(h), PSWIZB_NEXT);
    return FALSE;
}

INT_PTR CALLBACK licenseProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto update = [h] { PropSheet_SetWizButtons(GetParent(h), PSWIZB_BACK | (W.accepted ? PSWIZB_NEXT : 0)); };
    switch (m) {
        case WM_INITDIALOG: {
            setText(h, IDC_TEXT1, T->licenseIntro);
            setText(h, IDC_ACCEPT, T->accept);
            setText(h, IDC_DECLINE, T->decline);
            CheckRadioButton(h, IDC_ACCEPT, IDC_DECLINE, IDC_DECLINE);
            HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_LICENSE), MAKEINTRESOURCEW(10));  // RT_RCDATA
            if (r) {
                const char* text = static_cast<const char*>(LockResource(LoadResource(nullptr, r)));
                const int n = static_cast<int>(SizeofResource(nullptr, r));
                std::string s(text, static_cast<std::size_t>(n));
                std::string crlf;  // the edit control wants CR LF
                for (char ch : s) {
                    if (ch == '\n' && (crlf.empty() || crlf.back() != '\r')) crlf += '\r';
                    crlf += ch;
                }
                const int wn = MultiByteToWideChar(CP_UTF8, 0, crlf.data(), static_cast<int>(crlf.size()), nullptr, 0);
                std::wstring ws(static_cast<std::size_t>(wn), L'\0');
                MultiByteToWideChar(CP_UTF8, 0, crlf.data(), static_cast<int>(crlf.size()), ws.data(), wn);
                SetDlgItemTextW(h, IDC_LICENSE, ws.c_str());
            }
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(w) == IDC_ACCEPT || LOWORD(w) == IDC_DECLINE) {
                W.accepted = IsDlgButtonChecked(h, IDC_ACCEPT) == BST_CHECKED;
                update();
            }
            break;
        case WM_NOTIFY:
            if (reinterpret_cast<NMHDR*>(l)->code == PSN_SETACTIVE) update();
            break;
    }
    return FALSE;
}

void updateSpace(HWND h) {
    wchar_t buf[MAX_PATH];
    GetDlgItemTextW(h, IDC_DIR, buf, MAX_PATH);
    std::wstring root = fs::path(buf).root_path().wstring();
    ULARGE_INTEGER free{};
    if (root.empty() || !GetDiskFreeSpaceExW(root.c_str(), &free, nullptr, nullptr)) free.QuadPart = 0;
    setText(h, IDC_SPACE, format(T->space, static_cast<unsigned long long>((W.totalBytes >> 20) + 1), static_cast<unsigned long long>(free.QuadPart >> 20)));
}

INT_PTR CALLBACK folderProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_INITDIALOG:
            setText(h, IDC_TEXT1, T->folderIntro);
            setText(h, IDC_BROWSE, T->browse);
            setText(h, IDC_DIR, W.opt.dir);
            updateSpace(h);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == IDC_DIR && HIWORD(w) == EN_CHANGE) updateSpace(h);
            if (LOWORD(w) == IDC_BROWSE) {
                IFileOpenDialog* d = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, reinterpret_cast<void**>(&d)))) {
                    DWORD f = 0;
                    d->GetOptions(&f);
                    d->SetOptions(f | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                    d->SetTitle(T->pickFolder);
                    if (SUCCEEDED(d->Show(GetParent(h)))) {
                        IShellItem* item = nullptr;
                        if (SUCCEEDED(d->GetResult(&item))) {
                            PWSTR p = nullptr;
                            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                                std::wstring chosen = p;
                                if (fs::path(chosen).filename() != L"AETHER") chosen += L"\\AETHER";  // never spill into a shared folder
                                setText(h, IDC_DIR, chosen);
                                CoTaskMemFree(p);
                            }
                            item->Release();
                        }
                    }
                    d->Release();
                }
            }
            break;
        case WM_NOTIFY: {
            const auto code = reinterpret_cast<NMHDR*>(l)->code;
            if (code == PSN_SETACTIVE) PropSheet_SetWizButtons(GetParent(h), PSWIZB_BACK | PSWIZB_NEXT);
            if (code == PSN_WIZNEXT) {
                wchar_t buf[MAX_PATH];
                GetDlgItemTextW(h, IDC_DIR, buf, MAX_PATH);
                W.opt.dir = buf;
                while (!W.opt.dir.empty() && (W.opt.dir.back() == L'\\' || W.opt.dir.back() == L'/')) W.opt.dir.pop_back();
                if (W.opt.dir.size() < 4 || !fs::path(W.opt.dir).is_absolute()) {
                    SetWindowLongPtrW(h, DWLP_MSGRESULT, -1);  // stay on this page
                    return TRUE;
                }
            }
            break;
        }
    }
    return FALSE;
}

INT_PTR CALLBACK optionsProc(HWND h, UINT m, WPARAM, LPARAM l) {
    switch (m) {
        case WM_INITDIALOG:
            setText(h, IDC_TEXT1, T->optionsIntro);
            setText(h, IDC_DESKTOP, T->desktop);
            setText(h, IDC_STARTMENU, T->startMenu);
            CheckDlgButton(h, IDC_DESKTOP, W.opt.desktop ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(h, IDC_STARTMENU, W.opt.startMenu ? BST_CHECKED : BST_UNCHECKED);
            return TRUE;
        case WM_NOTIFY: {
            const auto code = reinterpret_cast<NMHDR*>(l)->code;
            if (code == PSN_SETACTIVE) {
                setText(h, IDC_TEXT2, format(T->ready, W.opt.dir.c_str()));
                PropSheet_SetWizButtons(GetParent(h), PSWIZB_BACK | PSWIZB_NEXT);
                PropSheet_SetNextText(GetParent(h), T->install);
            }
            if (code == PSN_WIZNEXT || code == PSN_WIZBACK) {
                W.opt.desktop = IsDlgButtonChecked(h, IDC_DESKTOP) == BST_CHECKED;
                W.opt.startMenu = IsDlgButtonChecked(h, IDC_STARTMENU) == BST_CHECKED;
            }
            break;
        }
    }
    return FALSE;
}

void onProgress(void* ctx, int permille, const std::wstring& file) {
    auto* text = new std::wstring(file);
    PostMessageW(static_cast<HWND>(ctx), WM_APP_PROGRESS, static_cast<WPARAM>(permille), reinterpret_cast<LPARAM>(text));
}

void startInstall(HWND h) {
    W.installing = true;
    if (W.worker.joinable()) W.worker.join();
    W.worker = std::thread([h] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // shortcuts
        auto* result = new std::wstring(install(W.opt, onProgress, h, &W.cancel));
        CoUninitialize();
        PostMessageW(h, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result));
    });
}

INT_PTR CALLBACK progressProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_INITDIALOG:
            setText(h, IDC_STATUS, T->installing);
            SendDlgItemMessageW(h, IDC_PROGRESS, PBM_SETRANGE32, 0, 1000);
            return TRUE;
        case WM_APP_PROGRESS: {
            std::unique_ptr<std::wstring> file(reinterpret_cast<std::wstring*>(l));
            SendDlgItemMessageW(h, IDC_PROGRESS, PBM_SETPOS, w, 0);
            setText(h, IDC_FILE, *file);
            return TRUE;
        }
        case WM_APP_DONE: {
            std::unique_ptr<std::wstring> err(reinterpret_cast<std::wstring*>(l));
            W.installing = false;
            if (err->empty()) {
                W.installed = true;
                PropSheet_SetWizButtons(GetParent(h), PSWIZB_NEXT);
                PropSheet_PressButton(GetParent(h), PSBTN_NEXT);
            } else if (MessageBoxW(GetParent(h), format(T->errWrite, err->c_str()).c_str(), T->caption, MB_RETRYCANCEL | MB_ICONERROR) == IDRETRY) {
                startInstall(h);
            } else {
                PropSheet_SetWizButtons(GetParent(h), PSWIZB_BACK);
            }
            return TRUE;
        }
        case WM_NOTIFY: {
            const auto code = reinterpret_cast<NMHDR*>(l)->code;
            if (code == PSN_SETACTIVE) {
                PropSheet_SetWizButtons(GetParent(h), 0);
                EnableWindow(GetDlgItem(GetParent(h), IDCANCEL), FALSE);
                SendDlgItemMessageW(h, IDC_PROGRESS, PBM_SETPOS, 0, 0);
                startInstall(h);
            }
            if (code == PSN_QUERYCANCEL) {
                SetWindowLongPtrW(h, DWLP_MSGRESULT, W.installing ? TRUE : FALSE);  // no cancelling half-way
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

INT_PTR CALLBACK finishProc(HWND h, UINT m, WPARAM, LPARAM l) {
    switch (m) {
        case WM_INITDIALOG:
            setText(h, IDC_TEXT1, format(T->finish, kVersion));
            setText(h, IDC_LAUNCH, T->launch);
            CheckDlgButton(h, IDC_LAUNCH, BST_CHECKED);
            return TRUE;
        case WM_NOTIFY: {
            const auto code = reinterpret_cast<NMHDR*>(l)->code;
            if (code == PSN_SETACTIVE) {
                PropSheet_SetWizButtons(GetParent(h), PSWIZB_FINISH);
                ShowWindow(GetDlgItem(GetParent(h), IDCANCEL), SW_HIDE);
            }
            if (code == PSN_WIZFINISH && IsDlgButtonChecked(h, IDC_LAUNCH) == BST_CHECKED) {
                const std::wstring exe = W.opt.dir + L"\\" + kExe;
                ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, W.opt.dir.c_str(), SW_SHOWNORMAL);
            }
            break;
        }
    }
    return FALSE;
}

// Asks before quitting (any page except while installing, where Cancel is disabled).
INT_PTR CALLBACK confirmCancel(HWND h, UINT m, WPARAM w, LPARAM l, DLGPROC inner) {
    if (m == WM_NOTIFY && reinterpret_cast<NMHDR*>(l)->code == PSN_QUERYCANCEL && !W.installed) {
        const bool stay = MessageBoxW(GetParent(h), T->quit, T->caption, MB_YESNO | MB_ICONQUESTION) != IDYES;
        SetWindowLongPtrW(h, DWLP_MSGRESULT, stay ? TRUE : FALSE);
        return TRUE;
    }
    return inner(h, m, w, l);
}
INT_PTR CALLBACK welcomeC(HWND h, UINT m, WPARAM w, LPARAM l) { return confirmCancel(h, m, w, l, welcomeProc); }
INT_PTR CALLBACK licenseC(HWND h, UINT m, WPARAM w, LPARAM l) { return confirmCancel(h, m, w, l, licenseProc); }
INT_PTR CALLBACK folderC(HWND h, UINT m, WPARAM w, LPARAM l) { return confirmCancel(h, m, w, l, folderProc); }
INT_PTR CALLBACK optionsC(HWND h, UINT m, WPARAM w, LPARAM l) { return confirmCancel(h, m, w, l, optionsProc); }

int runWizard() {
    Payload p;
    if (!p.open(selfPath())) {
        MessageBoxW(nullptr, T->errNoPayload, T->caption, MB_OK | MB_ICONERROR);
        return 1;
    }
    W.totalBytes = p.footer.totalBytes;
    struct PageDef {
        int id;
        DLGPROC proc;
        const wchar_t* title;
    };
    const PageDef defs[] = {
        {IDD_WELCOME, welcomeC, T->welcomeTitle}, {IDD_LICENSE, licenseC, T->licenseTitle}, {IDD_FOLDER, folderC, T->folderTitle},
        {IDD_OPTIONS, optionsC, T->optionsTitle}, {IDD_PROGRESS, progressProc, T->installingTitle}, {IDD_FINISH, finishProc, T->finishTitle},
    };
    std::vector<HPROPSHEETPAGE> pages;
    for (const auto& d : defs) {
        PROPSHEETPAGEW ps{};
        ps.dwSize = sizeof(ps);
        ps.dwFlags = PSP_USEHEADERTITLE;
        ps.hInstance = GetModuleHandleW(nullptr);
        ps.pszTemplate = MAKEINTRESOURCEW(d.id);
        ps.pfnDlgProc = d.proc;
        ps.pszHeaderTitle = d.title;
        pages.push_back(CreatePropertySheetPageW(&ps));
    }
    PROPSHEETHEADERW sh{};
    sh.dwSize = sizeof(sh);
    sh.dwFlags = PSH_WIZARD | PSH_AEROWIZARD | PSH_USEICONID;
    sh.hInstance = GetModuleHandleW(nullptr);
    sh.pszIcon = MAKEINTRESOURCEW(IDI_APP);
    sh.pszCaption = T->caption;
    sh.nPages = static_cast<UINT>(pages.size());
    sh.phpage = pages.data();
    PropertySheetW(&sh);
    W.cancel = true;
    if (W.worker.joinable()) W.worker.join();
    return W.installed ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_INDONESIAN) T = &kIndonesian;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);
    auto has = [&](const wchar_t* flag) {
        for (const auto& a : args)
            if (_wcsicmp(a.c_str(), flag) == 0) return true;
        return false;
    };
    const bool silent = has(L"/S");
    int code = 0;

    if (args.size() >= 3 && args[0] == L"--pack") {
        AttachConsole(ATTACH_PARENT_PROCESS);
        code = pack(args[1], args[2]);
    } else if (args.size() >= 2 && _wcsicmp(args[0].c_str(), L"/UNINSTALL-RUN") == 0) {
        Sleep(300);  // let the launching uninstall.exe exit
        code = uninstallFrom(args[1], silent);
        deleteSelfLater(args[1]);
    } else if (!hasPayload()) {
        code = uninstall(silent);  // uninstall.exe in the install folder
    } else if (silent) {
        Options o;
        o.dir = defaultInstallDir();
        for (const auto& a : args) {
            if (_wcsnicmp(a.c_str(), L"/D=", 3) == 0) o.dir = a.substr(3);
            if (_wcsicmp(a.c_str(), L"/NODESKTOP") == 0) o.desktop = false;
            if (_wcsicmp(a.c_str(), L"/NOSTARTMENU") == 0) o.startMenu = false;
        }
        code = install(o, nullptr, nullptr).empty() ? 0 : 1;
    } else {
        W.opt.dir = defaultInstallDir();
        code = runWizard();
    }
    CoUninitialize();
    return code;
}
