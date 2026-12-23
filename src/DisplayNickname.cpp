// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "DisplayNickname.h"

#include <QtCore/QByteArray>
#include <QtCore/QList>

namespace Mumble {
namespace DisplayNickname {

bool normalize(const QString &input, QString &normalized) {
	normalized.clear();

	if (QString::fromUtf8(input.toUtf8()) != input) {
		return false;
	}

	for (const uint codepoint : input.toUcs4()) {
		switch (QChar::category(codepoint)) {
			case QChar::Other_Control:
			case QChar::Other_Format:
			case QChar::Separator_Line:
			case QChar::Separator_Paragraph:
				return false;
			default:
				break;
		}
	}

	const QString trimmed = input.trimmed();
	if (trimmed.toUcs4().size() > MaxCodePoints) {
		return false;
	}

	normalized = trimmed;
	return true;
}

bool fromUtf8(const std::string &raw, QString &normalized) {
	normalized.clear();

	if (raw.find('\0') != std::string::npos) {
		return false;
	}

	const QByteArray bytes(raw.data(), static_cast< qsizetype >(raw.size()));
	const QString decoded = QString::fromUtf8(bytes.constData(), bytes.size());
	if (decoded.toUtf8() != bytes) {
		return false;
	}

	return normalize(decoded, normalized);
}

} // namespace DisplayNickname
} // namespace Mumble
