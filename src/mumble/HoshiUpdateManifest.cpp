// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "HoshiUpdateManifest.h"
#include "HoshiUpdatePublicKey.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QStringView>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <cmath>
#include <memory>
#include <utility>

namespace hoshi {
namespace {

constexpr qsizetype MaxManifestSize = 64 * 1024;
constexpr qint64 MaxArchiveSize = 268435456;
constexpr qint64 Sha256ChunkSize = 64 * 1024;

using BioPtr = std::unique_ptr<BIO, decltype(&BIO_free)>;
using PkeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using MdCtxPtr = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

bool verifyEd25519Signature(const QByteArray &message, const QByteArray &signature) {
	ERR_clear_error();

	BioPtr bio(BIO_new_mem_buf(hoshiUpdatePublicKeyPem, static_cast<int>(sizeof(hoshiUpdatePublicKeyPem) - 1)), &BIO_free);
	if (!bio) {
		ERR_clear_error();
		return false;
	}

	PkeyPtr pkey(PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr), &EVP_PKEY_free);
	if (!pkey || EVP_PKEY_get_id(pkey.get()) != EVP_PKEY_ED25519) {
		ERR_clear_error();
		return false;
	}

	MdCtxPtr ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
	if (!ctx) {
		ERR_clear_error();
		return false;
	}

	const bool verified = EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) == 1
						  && EVP_DigestVerify(ctx.get(),
											  reinterpret_cast<const unsigned char *>(signature.constData()),
											  static_cast<size_t>(signature.size()),
											  reinterpret_cast<const unsigned char *>(message.constData()),
											  static_cast<size_t>(message.size())) == 1;

	ERR_clear_error();
	return verified;
}

bool parseVersionParts(const QString &version, QStringList &parts) {
	static const QRegularExpression pattern(QStringLiteral("\\A[0-9]+\\.[0-9]+\\.[0-9]+\\z"));
	if (!pattern.match(version).hasMatch()) {
		return false;
	}
	parts = version.split(QLatin1Char('.'));
	return parts.size() == 3;
}

qsizetype leadingZeroCount(const QString &digits) {
	qsizetype count = 0;
	while (count < digits.size() - 1 && digits.at(count) == QLatin1Char('0')) {
		++count;
	}
	return count;
}

int compareNumericSegment(const QString &left, const QString &right) {
	const qsizetype leftTrim = leadingZeroCount(left);
	const qsizetype rightTrim = leadingZeroCount(right);
	const qsizetype leftLength = left.size() - leftTrim;
	const qsizetype rightLength = right.size() - rightTrim;
	if (leftLength != rightLength) {
		return leftLength < rightLength ? -1 : 1;
	}
	return QStringView(left).mid(leftTrim, leftLength).compare(QStringView(right).mid(rightTrim, rightLength));
}

bool isLowercaseHexSha256(const QString &text) {
	if (text.size() != 64) {
		return false;
	}
	for (const QChar ch : text) {
		const bool isDigit = ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
		const bool isHexAlpha = ch >= QLatin1Char('a') && ch <= QLatin1Char('f');
		if (!isDigit && !isHexAlpha) {
			return false;
		}
	}
	return true;
}

bool isPlainTextChangelogEntry(const QString &text) {
	for (const QChar ch : text) {
		if (ch.category() == QChar::Other_Control && ch != QLatin1Char('\t') && ch != QLatin1Char('\n')
			&& ch != QLatin1Char('\r')) {
			return false;
		}
	}
	return true;
}

} // namespace

bool verifyManifest(const QByteArray &json, const QByteArray &signature, UpdateManifest &out, QString &error) {
	if (json.isEmpty() || json.size() > MaxManifestSize) {
		error = QStringLiteral("Manifest size is invalid");
		return false;
	}
	if (json.size() >= 3 && static_cast<unsigned char>(json.at(0)) == 0xEF
		&& static_cast<unsigned char>(json.at(1)) == 0xBB && static_cast<unsigned char>(json.at(2)) == 0xBF) {
		error = QStringLiteral("Manifest must not contain a UTF-8 BOM");
		return false;
	}

	QStringDecoder utf8Decoder(QStringConverter::Utf8);
	const QString decodedText = utf8Decoder.decode(json);
	if (utf8Decoder.hasError()) {
		error = QStringLiteral("Manifest is not valid UTF-8");
		return false;
	}

	if (signature.size() != 64) {
		error = QStringLiteral("Signature must be 64 bytes");
		return false;
	}
	if (!verifyEd25519Signature(json, signature)) {
		error = QStringLiteral("Manifest signature verification failed");
		return false;
	}

	QJsonParseError parseError;
	const QJsonDocument doc = QJsonDocument::fromJson(decodedText.toUtf8(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		error = QStringLiteral("Manifest is not a valid JSON object");
		return false;
	}

	const QJsonObject object = doc.object();
	const QJsonValue versionValue = object.value(QStringLiteral("version"));
	const QJsonValue fileValue = object.value(QStringLiteral("file"));
	const QJsonValue sizeValue = object.value(QStringLiteral("size"));
	const QJsonValue sha256Value = object.value(QStringLiteral("sha256"));
	const QJsonValue changelogValue = object.value(QStringLiteral("changelog"));
	const QJsonValue forceUpdateValue = object.value(QStringLiteral("forceUpdate"));

	if (!versionValue.isString() || !fileValue.isString() || !sizeValue.isDouble() || !sha256Value.isString()
		|| !changelogValue.isArray() || !forceUpdateValue.isBool()) {
		error = QStringLiteral("Manifest has missing or mistyped fields");
		return false;
	}

	UpdateManifest manifest;
	manifest.version = versionValue.toString();
	QStringList versionParts;
	if (!parseVersionParts(manifest.version, versionParts)) {
		error = QStringLiteral("Manifest version must have three numeric parts");
		return false;
	}

	const QString expectedFile =
		QStringLiteral("releases/Mumble_Hoshi_Portable_x64_v") + manifest.version + QStringLiteral(".zip");
	manifest.file = fileValue.toString();
	if (manifest.file != expectedFile) {
		error = QStringLiteral("Manifest file name does not match version");
		return false;
	}

	const double sizeNumber = sizeValue.toDouble();
	if (sizeNumber < 1.0 || sizeNumber > static_cast<double>(MaxArchiveSize) || std::floor(sizeNumber) != sizeNumber) {
		error = QStringLiteral("Manifest archive size is out of range");
		return false;
	}
	manifest.size = static_cast<qint64>(sizeNumber);

	const QString sha256Text = sha256Value.toString();
	if (!isLowercaseHexSha256(sha256Text)) {
		error = QStringLiteral("Manifest sha256 must be 64 lowercase hex characters");
		return false;
	}
	manifest.sha256 = sha256Text.toLatin1();

	const QJsonArray changelogArray = changelogValue.toArray();
	manifest.changelog.reserve(changelogArray.size());
	for (const QJsonValue &entry : changelogArray) {
		if (!entry.isString() || !isPlainTextChangelogEntry(entry.toString())) {
			error = QStringLiteral("Manifest changelog must contain plain text strings");
			return false;
		}
		manifest.changelog.append(entry.toString());
	}
	manifest.forceUpdate = forceUpdateValue.toBool();

	out = std::move(manifest);
	error.clear();
	return true;
}

bool isNewerVersion(const QString &candidate, const QString &current) {
	QStringList candidateParts;
	QStringList currentParts;
	if (!parseVersionParts(candidate, candidateParts) || !parseVersionParts(current, currentParts)) {
		return false;
	}

	for (int i = 0; i < 3; ++i) {
		const int cmp = compareNumericSegment(candidateParts.at(i), currentParts.at(i));
		if (cmp != 0) {
			return cmp > 0;
		}
	}
	return false;
}

bool verifyArchive(const QString &path, const UpdateManifest &manifest, QString &error) {
	const QFileInfo fileInfo(path);
	if (!fileInfo.exists() || !fileInfo.isFile() || fileInfo.size() != manifest.size) {
		error = QStringLiteral("Archive does not exist or has unexpected size");
		return false;
	}

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		error = QStringLiteral("Unable to open archive for hashing");
		return false;
	}

	QCryptographicHash hash(QCryptographicHash::Sha256);
	while (!file.atEnd()) {
		const QByteArray chunk = file.read(Sha256ChunkSize);
		if (chunk.isEmpty()) {
			if (file.error() != QFileDevice::NoError) {
				error = QStringLiteral("Error reading archive");
				return false;
			}
			break;
		}
		hash.addData(chunk);
	}
	if (file.error() != QFileDevice::NoError || QFileInfo(path).size() != manifest.size) {
		error = QStringLiteral("Archive changed while hashing");
		return false;
	}

	if (hash.result().toHex() != manifest.sha256) {
		error = QStringLiteral("Archive SHA-256 digest mismatch");
		return false;
	}

	error.clear();
	return true;
}

} // namespace hoshi
