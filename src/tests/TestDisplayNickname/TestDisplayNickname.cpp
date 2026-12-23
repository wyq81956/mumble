// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "DisplayNickname.h"
#include "Mumble.pb.h"

#include <QDebug>
#include <QList>
#include <QObject>
#include <QTest>
#include <QString>

#include <string>

using Mumble::DisplayNickname::MaxCodePoints;
using Mumble::DisplayNickname::fromUtf8;
using Mumble::DisplayNickname::normalize;

class TestDisplayNickname : public QObject {
	Q_OBJECT

private:
	static QString makeUtf8CharRepeated(int count, const char *utf8Char) {
		QString result;
		const QString unit = QString::fromUtf8(utf8Char);
		for (int i = 0; i < count; ++i) {
			result.append(unit);
		}
		return result;
	}

private slots:
	void trimAndEmpty() {
		QString normalized;

		QVERIFY(normalize(QStringLiteral("  Alice  "), normalized));
		QCOMPARE(normalized, QStringLiteral("Alice"));

		QVERIFY(normalize(QStringLiteral("A  B"), normalized));
		QCOMPARE(normalized, QStringLiteral("A  B"));

		// Empty or whitespace-only nicknames normalize to empty (clears nickname -> fallback to username).
		QVERIFY(normalize(QString(), normalized));
		QVERIFY(normalized.isEmpty());
		QVERIFY(normalize(QStringLiteral("   "), normalized));
		QVERIFY(normalized.isEmpty());
	}

	void codePointLimitCountsUnicodeCodePoints() {
		QString normalized;
		// U+6D4B (BMP, 1 UTF-16 unit) and U+1F600 (astral, 2 UTF-16 units).
		const QString bmpChars   = makeUtf8CharRepeated(32, "\xE6\xB5\x8B");
		const QString emojiChars = makeUtf8CharRepeated(32, "\xF0\x9F\x98\x80");

		QCOMPARE(bmpChars.length(), 32);
		QVERIFY(normalize(bmpChars, normalized));
		QCOMPARE(normalized, bmpChars);

		QCOMPARE(emojiChars.length(), 64);
		QCOMPARE(emojiChars.toUcs4().size(), 32);
		QVERIFY(normalize(emojiChars, normalized));
		QCOMPARE(normalized, emojiChars);

		QVERIFY(!normalize(makeUtf8CharRepeated(33, "\xE6\xB5\x8B"), normalized));
		QVERIFY(!normalize(makeUtf8CharRepeated(33, "\xF0\x9F\x98\x80"), normalized));

		QVERIFY(normalize(QString(MaxCodePoints, QLatin1Char('a')), normalized));
	}

	void rejectsControlNewlineAndBidiCharacters() {
		QString normalized;
		const QList< QChar > forbiddenChars = {
			QChar(0x0000), QChar(0x0007), QChar(0x0009), QChar(0x000A), QChar(0x000D), QChar(0x001F), QChar(0x007F),
			QChar(0x0085), QChar(0x061C), QChar(0x200B), QChar(0x200E), QChar(0x200F), QChar(0x2028), QChar(0x2029),
			QChar(0x202A), QChar(0x202B), QChar(0x202C), QChar(0x202D), QChar(0x202E), QChar(0x2066), QChar(0x2067),
			QChar(0x2068), QChar(0x2069), QChar(0xFEFF),
		};

		for (const QChar &ch : forbiddenChars) {
			QVERIFY2(!normalize(QStringLiteral("ok%1name").arg(ch), normalized),
					 qPrintable(QStringLiteral("Accepted forbidden U+%1").arg(static_cast< unsigned int >(ch.unicode()), 4, 16,
																			QLatin1Char('0'))));
			// Also reject control/newline characters at the edges instead of silently trimming them away.
			QVERIFY(!normalize(ch + QStringLiteral("name"), normalized));
			QVERIFY(!normalize(QStringLiteral("name") + ch, normalized));
		}
	}

	void rejectsInvalidUtf8AndEmbeddedNul() {
		QString normalized;

		QVERIFY(!fromUtf8(std::string("\xFF", 1), normalized));
		QVERIFY(!fromUtf8(std::string("\xC0\x80", 2), normalized));          // overlong encoding of NUL
		QVERIFY(!fromUtf8(std::string("\xE4\xB8", 2), normalized));          // truncated 3-byte sequence
		QVERIFY(!fromUtf8(std::string("\xED\xA0\x80", 3), normalized));      // UTF-8 encoded surrogate U+D800
		QVERIFY(!fromUtf8(std::string("ab\0cd", 5), normalized));            // embedded NUL byte
		QVERIFY(!fromUtf8(std::string("bad\xE2\x80", 5), normalized));       // truncated U+2028 prefix

		// Valid UTF-8 multibyte string with surrounding spaces gets trimmed.
		const std::string raw = std::string("  ") + "\xE6\x98\xB5" "\xE7\xA7\xB0" "\xF0\x9F\x98\x80" "  ";
		QVERIFY(fromUtf8(raw, normalized));
		QCOMPARE(normalized, QString::fromUtf8("\xE6\x98\xB5" "\xE7\xA7\xB0" "\xF0\x9F\x98\x80"));

		// Explicitly sent empty string is valid and means "clear nickname".
		QVERIFY(fromUtf8(std::string(), normalized));
		QVERIFY(normalized.isEmpty());
	}

	void rejectsLoneSurrogatesInQString() {
		QString normalized;
		QString loneHigh;
		loneHigh.append(QChar(0xD800));
		loneHigh.append(QLatin1Char('x'));
		QVERIFY(!normalize(loneHigh, normalized));

		QString loneLow;
		loneLow.append(QChar(0xDC00));
		QVERIFY(!normalize(loneLow, normalized));
	}

	void protoFieldPresenceActsAsCapabilityMarker() {
		const MumbleProto::UserState sample;
		const auto *field = sample.GetDescriptor()->FindFieldByName("display_nickname");
		QVERIFY(field != nullptr);
		QCOMPARE(field->number(), 1001);

		// Old-style state without the field has it absent.
		MumbleProto::UserState initial;
		initial.set_session(1);
		initial.set_name("LoginUser");
		QVERIFY(!initial.has_display_nickname());

		// Explicitly setting an empty display_nickname must survive serialization (capability marker).
		MumbleProto::UserState marked = initial;
		marked.set_display_nickname("");
		QVERIFY(marked.has_display_nickname());
		QCOMPARE(marked.name(), std::string("LoginUser"));

		MumbleProto::UserState parsed;
		QVERIFY(parsed.ParseFromString(marked.SerializeAsString()));
		QVERIFY(parsed.has_display_nickname());
		QCOMPARE(parsed.display_nickname(), std::string());
		QCOMPARE(parsed.name(), std::string("LoginUser"));

		MumbleProto::UserState withNick = initial;
		withNick.set_display_nickname("Public Nick");
		QVERIFY(parsed.ParseFromString(withNick.SerializeAsString()));
		QVERIFY(parsed.has_display_nickname());
		QCOMPARE(parsed.display_nickname(), std::string("Public Nick"));
	}
};

QTEST_MAIN(TestDisplayNickname)
#include "TestDisplayNickname.moc"
