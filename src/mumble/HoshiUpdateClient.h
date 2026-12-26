// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_HOSHIUPDATECLIENT_H_
#define MUMBLE_MUMBLE_HOSHIUPDATECLIENT_H_

#include "HoshiUpdateManifest.h"

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <memory>

class MainWindow;
class QFile;
class QMessageBox;
class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QProgressDialog;
class QTemporaryDir;

namespace hoshi {

class HoshiUpdateClient : public QObject {
public:
	explicit HoshiUpdateClient(MainWindow *window);
	~HoshiUpdateClient() override;

	void start();

private:
	enum class State { Idle, FetchingManifest, FetchingSignature, Downloading };

	void setupMenu();
	void loadSettings();
	void persistSettings();
	void cleanupOldStagingDirs();

	void checkForUpdate(bool manual);
	void fetchSignature();
	void startDownload();
	void cancelDownload();
	void showUpdatePrompt();
	void showRestartPrompt();
	void launchHelperAndQuit();

	void handleManifestReply(QNetworkReply *reply);
	void handleSignatureReply(QNetworkReply *reply);
	void handleArchiveReadyRead(QNetworkReply *reply);
	void handleArchiveFinished(QNetworkReply *reply);

	QNetworkRequest buildRequest(const QUrl &url) const;
	void detachActiveReply();
	void closeProgressDialog();
	void resetOperation(bool removeStaging);
	void failCurrentOperation(const QString &reason, bool forceNotify);
	void showMessage(const QString &title, const QString &text, bool warning);

	QPointer< MainWindow > m_window;
	QNetworkAccessManager *m_nam = nullptr;
	State m_state               = State::Idle;
	bool m_manual               = false;
	bool m_autoCheck            = true;
	bool m_started              = false;
	bool m_quitRequested        = false;
	QUrl m_baseUrl;
	QString m_abortReason;
	QString m_skipVersion;
	UpdateManifest m_manifest;
	QByteArray m_manifestJson;
	QByteArray m_manifestSig;
	QNetworkReply *m_reply = nullptr;
	qint64 m_maxResponseBytes = 0;
	qint64 m_downloadedBytes  = 0;
	std::unique_ptr< QFile > m_archiveFile;
	std::unique_ptr< QTemporaryDir > m_stagingDir;
	QTimer m_startupTimer;
	QTimer m_periodicTimer;
	QTimer m_timeoutTimer;
	QPointer< QMessageBox > m_infoBox;
	QPointer< QMessageBox > m_promptBox;
	QPointer< QProgressDialog > m_progressDialog;
};

} // namespace hoshi

#endif // MUMBLE_MUMBLE_HOSHIUPDATECLIENT_H_
