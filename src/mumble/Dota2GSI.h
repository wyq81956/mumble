// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_DOTA2GSI_H_
#define MUMBLE_MUMBLE_DOTA2GSI_H_

#include <QTcpServer>
#include <QTimer>

class QAction;
class QWidget;

QAction *createDota2Action(QWidget *parent);

class Dota2GSI : public QObject {
	Q_OBJECT
public:
	explicit Dota2GSI(QObject *parent = nullptr);
	static constexpr quint16 port = 45702;
	bool start(const QString &token, quint16 listenPort = port);
	void stop();
	QByteArray configuration() const;
	quint16 serverPort() const { return m_server.serverPort(); }
	QString error() const { return m_server.errorString(); }
	bool connected() const { return m_timeout.isActive(); }
	int heroId() const { return m_id; }
	QString heroName() const { return m_name; }

signals:
	void changed();

private:
	QTcpServer m_server;
	QTimer m_timeout;
	QString m_token;
	int m_id = 0;
	QString m_name;
	void acceptConnections();
	void readRequest(QTcpSocket *socket);
	void updateHero(int id, const QString &name);
};

#endif
