// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_DISPLAYNICKNAME_H_
#define MUMBLE_DISPLAYNICKNAME_H_

#include <QtCore/QString>

#include <string>

namespace Mumble {
namespace DisplayNickname {

constexpr int MaxCodePoints = 32;

/**
 * Validates and trims a plain-text display nickname.
 * An empty (or whitespace-only) input normalizes to an empty nickname, which
 * means falling back to the username. Rejects control characters, line and
 * paragraph separators, bidirectional formatting characters, lone surrogates
 * and strings longer than MaxCodePoints Unicode code points.
 */
bool normalize(const QString &input, QString &normalized);

/**
 * Decodes a strict UTF-8 byte string and applies normalize().
 */
bool fromUtf8(const std::string &raw, QString &normalized);

} // namespace DisplayNickname
} // namespace Mumble

#endif // MUMBLE_DISPLAYNICKNAME_H_
