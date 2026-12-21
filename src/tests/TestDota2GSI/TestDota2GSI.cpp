// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "Dota2GSI.h"
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QtTest>

class TestDota2GSI : public QObject {
	Q_OBJECT
	Dota2GSI gsi;
	void post(const QByteArray &body, int code = 200) {
		QTcpSocket socket;
		socket.setProxy(QNetworkProxy::NoProxy);
		socket.connectToHost(QHostAddress::LocalHost, gsi.serverPort());
		QVERIFY(socket.waitForConnected(1000));
		socket.write("POST / HTTP/1.1\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n"
					 + body.left(3));
		socket.flush();
		QTest::qWait(5);
		socket.write(body.mid(3));
		QTRY_VERIFY_WITH_TIMEOUT(socket.bytesAvailable() > 0, 2000);
		QVERIFY(socket.readAll().startsWith(QByteArray("HTTP/1.1 " + QByteArray::number(code))));
	}
private slots:
	void snapshots() {
		QVERIFY(gsi.start("test", 0));
		QVERIFY(gsi.configuration().contains(QByteArray("127.0.0.1:" + QByteArray::number(gsi.serverPort()))));
		QVERIFY(!gsi.connected());
		const QByteArray axe = R"({"auth":{"token":"test"},"hero":{"id":2,"name":"npc_dota_hero_axe","alive":false}})";
		post(axe);
		QVERIFY(gsi.connected());
		QCOMPARE(gsi.heroId(), 2);
		QCOMPARE(gsi.heroName(), QStringLiteral("npc_dota_hero_axe"));
		post(R"({"auth":{"token":"wrong"}})", 403);
		post("broken", 400);
		QCOMPARE(gsi.heroId(), 2);
		post(R"({"auth":{"token":"test"},"hero":{"id":22,"name":"npc_dota_hero_zuus"}})");
		QCOMPARE(gsi.heroId(), 22);
		post(R"({"auth":{"token":"test"},"hero":{"team2":{"player0":{"id":2}}}})");
		QCOMPARE(gsi.heroId(), 0);
		post(axe);
		post(
			R"({"auth":{"token":"test"},"map":{"game_state":"DOTA_GAMERULES_STATE_POST_GAME"},"hero":{"id":2,"name":"npc_dota_hero_axe"}})");
		QCOMPARE(gsi.heroId(), 0);
		post(axe);
		QTRY_VERIFY_WITH_TIMEOUT(!gsi.connected(), 17000);
		QCOMPARE(gsi.heroId(), 0);
		post(axe);
		QCOMPARE(gsi.heroId(), 2);
		gsi.stop();
		QVERIFY(!gsi.connected());
		QCOMPARE(gsi.serverPort(), 0);
		QCOMPARE(gsi.heroId(), 0);
	}
};
QTEST_GUILESS_MAIN(TestDota2GSI)
#include "TestDota2GSI.moc"
