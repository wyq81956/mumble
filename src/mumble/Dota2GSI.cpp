// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "Dota2GSI.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QTcpSocket>

Dota2GSI::Dota2GSI(QObject *parent) : QObject(parent) {
	m_server.setProxy(QNetworkProxy::NoProxy);
	connect(&m_server, &QTcpServer::newConnection, this, &Dota2GSI::acceptConnections);
	m_timeout.setSingleShot(true);
	m_timeout.setInterval(15000);
	connect(&m_timeout, &QTimer::timeout, this, [this]() { updateHero(0, {}); });
}

bool Dota2GSI::start(const QString &token, quint16 listenPort) {
	if (token.isEmpty())
		return false;
	if (!m_server.isListening() && !m_server.listen(QHostAddress::LocalHost, listenPort))
		return false;
	m_token = token;
	return true;
}

void Dota2GSI::stop() {
	m_server.close();
	for (QTcpSocket *socket : m_server.findChildren< QTcpSocket * >())
		socket->abort();
	m_token.clear();
	m_timeout.stop();
	updateHero(0, {});
}

QByteArray Dota2GSI::configuration() const {
	return QStringLiteral(R"cfg("Mumble Hoshi"
{
    "uri" "http://127.0.0.1:%1/"
    "timeout" "3.0"
    "buffer" "0.2"
    "throttle" "0.5"
    "heartbeat" "5.0"
    "auth" { "token" "%2" }
    "data"
    {
        "map" "1"
        "hero" "1"
    }
}
)cfg")
		.arg(serverPort())
		.arg(m_token)
		.toUtf8();
}

void Dota2GSI::acceptConnections() {
	while (QTcpSocket *socket = m_server.nextPendingConnection()) {
		connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
		if (m_server.findChildren< QTcpSocket * >().size() > 8) {
			socket->abort();
			continue;
		}
		socket->setReadBufferSize(65536);
		QTimer::singleShot(4000, socket, &QTcpSocket::abort);
		connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { readRequest(socket); });
	}
}

void Dota2GSI::readRequest(QTcpSocket *socket) {
	// GSI sends one JSON snapshot per POST. Close after each reply to avoid retaining partial requests.
	const QByteArray request = socket->peek(65536);
	const qsizetype end      = request.indexOf("\r\n\r\n");
	if (end < 0 && request.size() < 8192)
		return;
	auto reply = [socket](const QByteArray &status) {
		socket->write("HTTP/1.1 " + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
		socket->disconnectFromHost();
	};
	if (end < 0 || end > 8192 || !request.startsWith("POST / HTTP/1."))
		return reply("400 Bad Request");
	int length                      = -1;
	const QList< QByteArray > lines = request.left(end).split('\n');
	for (const QByteArray &line : lines) {
		const QByteArray lower = line.toLower();
		if (lower.startsWith("transfer-encoding:"))
			return reply("400 Bad Request");
		if (lower.startsWith("content-length:")) {
			if (length != -1)
				return reply("400 Bad Request");
			length = line.mid(15).trimmed().toInt();
			if (length <= 0 || length > 49152)
				return reply("400 Bad Request");
		}
	}
	if (length == -1)
		return reply("411 Length Required");
	if (request.size() < end + 4 + length)
		return;

	const QJsonDocument doc = QJsonDocument::fromJson(request.mid(end + 4, length));
	if (!doc.isObject())
		return reply("400 Bad Request");
	const QJsonObject root = doc.object();
	if (m_token.isEmpty() || root.value("auth").toObject().value("token").toString() != m_token)
		return reply("403 Forbidden");

	const QJsonObject map  = root.value("map").toObject();
	const QString state    = map.value("game_state").toString();
	const QJsonObject hero = root.value("hero").toObject();
	const int id           = hero.value("id").toInt();
	const QString name     = hero.value("name").toString();
	static const QRegularExpression validName(QStringLiteral("^npc_dota_hero_[a-z0-9_]{1,80}$"));
	const bool wasConnected = connected();
	m_timeout.start();
	// Spectator snapshots group heroes by team instead of supplying a local hero.
	const bool playing = !map.value("is_watching").toBool() && !state.endsWith("_POST_GAME")
						 && !state.endsWith("_DISCONNECT") && !state.endsWith("_INIT");
	if (playing && id > 0 && validName.match(name).hasMatch()) {
		if (!wasConnected || id != m_id || name != m_name)
			updateHero(id, name);
	} else if (!wasConnected || m_id != 0) {
		updateHero(0, {});
	}
	reply("200 OK");
}

void Dota2GSI::updateHero(int id, const QString &name) {
	m_id   = id;
	m_name = name;
	emit changed();
}
