// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_HOSHIUPDATEMANIFEST_H_
#define MUMBLE_MUMBLE_HOSHIUPDATEMANIFEST_H_

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace hoshi {

struct UpdateManifest {
	QString version;
	QString file;
	qint64 size = 0;
	QByteArray sha256;
	QStringList changelog;
	bool forceUpdate = false;
};

bool verifyManifest(const QByteArray &json, const QByteArray &signature, UpdateManifest &out, QString &error);
bool isNewerVersion(const QString &candidate, const QString &current);
bool verifyArchive(const QString &path, const UpdateManifest &manifest, QString &error);

} // namespace hoshi

#endif // MUMBLE_MUMBLE_HOSHIUPDATEMANIFEST_H_
