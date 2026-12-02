// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include <QFile>
#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QHttpServerWebSocketUpgradeResponse>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QUrlQuery>
#include <QWebSocket>

namespace aether::app {

RemoteController::RemoteController(AppController* app) : QObject(app), app_(app) {}

RemoteController::~RemoteController() { stop(); }

QStringList RemoteController::urls() const {
    QStringList r;
    if (!tcp_) return r;
    const QString t = requireToken_ ? "/?token=" + token_ : "/";
    r << QString("http://127.0.0.1:%1%2").arg(port_).arg(t);
    if (lan_)
        for (const auto& a : QNetworkInterface::allAddresses())
            if (a.protocol() == QAbstractSocket::IPv4Protocol && !a.isLoopback() && !a.isLinkLocal())
                r << QString("http://%1:%2%3").arg(a.toString()).arg(port_).arg(t);
    return r;
}

bool RemoteController::authorized(const QHttpServerRequest& r) const {
    if (!requireToken_) return true;
    if (QUrlQuery(r.url()).queryItemValue("token") == token_) return true;
    return r.value("Authorization") == ("Bearer " + token_).toUtf8();
}

QByteArray RemoteController::statusJson() const {
    QJsonObject o;
    o["format"] = "AETHER status";
    o["session"] = app_->sessionName();
    o["sampleRate"] = app_->sampleRate();
    o["emergencyStopped"] = app_->emergencyStopped();
    o["meters"] = QJsonArray::fromVariantList(app_->splController()->meters());
    const auto gen = app_->genController()->status();
    o["generator"] = QJsonObject{{"enabled", gen.value("enabled").toBool()}, {"level", gen.value("level").toDouble()},
                                 {"device", gen.value("deviceName").toString()}};
    QJsonArray engines;
    for (const auto& e : app_->tfController()->engines()) {
        const auto m = e.toMap();
        engines.append(QJsonObject{{"kind", "transfer"}, {"name", m["name"].toString()}, {"delayMs", m["delayMs"].toDouble()}});
    }
    for (const auto& e : app_->rtaController()->engines()) {
        const auto m = e.toMap();
        engines.append(QJsonObject{{"kind", "spectrum"}, {"name", m["name"].toString()}, {"channel", m["channelName"].toString()}});
    }
    o["engines"] = engines;
    o["streams"] = QJsonArray::fromVariantList(app_->streams());
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QString RemoteController::start(int port, bool lan, bool requireToken) {
    stop();
    port_ = port;
    lan_ = lan;
    requireToken_ = requireToken;
    if (requireToken_ && token_.isEmpty()) token_ = QString::number(QRandomGenerator::global()->generate64(), 36);
    server_ = std::make_unique<QHttpServer>();
    auto deny = [] { return QHttpServerResponse(QHttpServerResponder::StatusCode::Unauthorized); };
    server_->route("/", QHttpServerRequest::Method::Get, [this, deny](const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        QFile f(":/qt/qml/Aether/web/index.html");
        if (!f.open(QIODevice::ReadOnly)) return QHttpServerResponse(QHttpServerResponder::StatusCode::NotFound);
        return QHttpServerResponse("text/html; charset=utf-8", f.readAll());
    });
    server_->route("/api/v1/status", QHttpServerRequest::Method::Get, [this, deny](const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        return QHttpServerResponse("application/json", statusJson());
    });
    server_->route("/api/v1/spl", QHttpServerRequest::Method::Get, [this, deny](const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        return QHttpServerResponse(QJsonArray::fromVariantList(app_->splController()->meters()));
    });
    server_->route("/api/v1/channels", QHttpServerRequest::Method::Get, [this, deny](const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        return QHttpServerResponse(QJsonArray::fromVariantList(app_->channels()));
    });
    server_->route("/api/v1/logs", QHttpServerRequest::Method::Get, [this, deny](const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        return QHttpServerResponse(QJsonArray::fromVariantList(app_->splController()->logs()));
    });
    server_->route("/api/v1/logs/<arg>", QHttpServerRequest::Method::Get, [this, deny](qint64 id, const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        QJsonObject o;
        o["integrity"] = QJsonObject::fromVariantMap(app_->splController()->verifyLog(id));
        o["records"] = QJsonArray::fromVariantList(app_->splController()->logSeries(id));
        return QHttpServerResponse(o);
    });
    // Remote clients may stop sound, never start it.
    server_->route("/api/v1/emergency-stop", QHttpServerRequest::Method::Post, [this, deny](const QHttpServerRequest& r) {
        if (!authorized(r)) return deny();
        QMetaObject::invokeMethod(app_, [this] { app_->emergencyStop(); }, Qt::QueuedConnection);
        return QHttpServerResponse(QJsonObject{{"ok", true}});
    });
    server_->addWebSocketUpgradeVerifier(this, [this](const QHttpServerRequest& r) {
        if (r.url().path() == "/ws" && authorized(r)) return QHttpServerWebSocketUpgradeResponse::accept();
        return QHttpServerWebSocketUpgradeResponse::deny();
    });
    connect(server_.get(), &QHttpServer::newWebSocketConnection, this, [this] {
        while (server_ && server_->hasPendingWebSocketConnections()) {
            QWebSocket* s = server_->nextPendingWebSocketConnection().release();
            s->setParent(this);
            sockets_.push_back(s);
            connect(s, &QWebSocket::disconnected, this, [this, s] {
                std::erase(sockets_, s);
                s->deleteLater();
                emit stateChanged();
            });
            connect(s, &QWebSocket::textMessageReceived, this, [this](const QString& msg) {
                if (msg == "emergency-stop") app_->emergencyStop();
            });
            emit stateChanged();
        }
    });
    tcp_ = new QTcpServer(this);
    if (!tcp_->listen(lan ? QHostAddress::Any : QHostAddress::LocalHost, static_cast<quint16>(port)) || !server_->bind(tcp_)) {
        const QString err = tcp_->errorString();
        delete tcp_;
        tcp_ = nullptr;
        server_.reset();
        return "cannot listen on port " + QString::number(port) + ": " + err;
    }
    app_->logEvent("Remote", "server started on port " + QString::number(port) + (lan ? " (LAN)" : " (this computer only)"));
    emit stateChanged();
    return {};
}

void RemoteController::stop() {
    for (QWebSocket* s : sockets_) {
        s->disconnect(this);
        s->close();
        s->deleteLater();
    }
    sockets_.clear();
    server_.reset();
    if (tcp_) {
        tcp_->close();
        tcp_->deleteLater();
        tcp_ = nullptr;
    }
    emit stateChanged();
}

void RemoteController::tick() {
    static int n = 0;
    if (sockets_.empty() || ++n % 8 != 0) return;  // ~4 updates per second
    const QString msg = QString::fromUtf8(statusJson());
    for (QWebSocket* s : sockets_) s->sendTextMessage(msg);
}

}  // namespace aether::app
