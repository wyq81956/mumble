// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_HOSHICLIENTVERSION_H_
#define MUMBLE_MUMBLE_HOSHICLIENTVERSION_H_

#include <QString>

namespace hoshi {

inline QString hoshiClientVersion() {
	return QStringLiteral("1.1.0");
}

inline QString hoshiClientTitle() {
	return QStringLiteral("Mumble_Hoshi定制版 v") + hoshiClientVersion();
}

} // namespace hoshi

#endif // MUMBLE_MUMBLE_HOSHICLIENTVERSION_H_
