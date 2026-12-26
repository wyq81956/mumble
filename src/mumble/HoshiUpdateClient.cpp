// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "HoshiUpdateClient.h"

#if defined(Q_OS_WIN)
#	include "win.h"
#	include <shellapi.h>
#endif

#include "HoshiClientVersion.h"
#include "MainWindow.h"

#include <QAbstractButton>
#include <QAction>
#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QList>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QSettings>
#include <QTemporaryDir>
#include <QVariant>
#include <QWidget>

#include <chrono>
#include <memory>
#include <utility>

#include "Global.h"

namespace {

constexpr qint64 MAX_MANIFEST_BYTES     = 64 * 1024;
constexpr qint64 EXPECTED_SIG_BYTES     = 64;
constexpr qint64 MAX_ARCHIVE_BYTES      = 268435456;
constexpr int STARTUP_DELAY_MS          = 30 * 1000;
constexpr int PERIODIC_INTERVAL_MS      = 6 * 60 * 60 * 1000;
constexpr int MANIFEST_TIMEOUT_MS       = 30 * 1000;
constexpr int ARCHIVE_TIMEOUT_MS        = 10 * 60 * 1000;
constexpr qint64 STALL_TIMEOUT_MS       = 30 * 1000;
constexpr int MAX_CLEANUP_DEPTH         = 32;

QString portableRootPath() {
	return QDir::cleanPath(QCoreApplication::applicationDirPath());
}

QString settingsIniPath() {
	return QDir(portableRootPath()).filePath(QStringLiteral("Data/hoshi-update.ini"));
}

QUrl loadBaseUrl() {
	const QString iniPath = QDir(portableRootPath()).filePath(QStringLiteral("update.ini"));
	if (!QFileInfo::exists(iniPath)) {
		return QUrl();
	}

	QSettings ini(iniPath, QSettings::IniFormat);
	ini.beginGroup(QStringLiteral("Update"));
	const QString configured = ini.value(QStringLiteral("BaseUrl")).toString().trimmed();
	ini.endGroup();
	if (configured.isEmpty()) {
		return QUrl();
	}

	const QUrl url(configured, QUrl::StrictMode);
	if (!url.isValid() || url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0 || url.host().isEmpty()
		|| !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() || configured.contains(QLatin1Char('?'))
		|| configured.contains(QLatin1Char('#'))) {
		qWarning("HoshiUpdate: ignoring invalid BaseUrl in update.ini");
		return QUrl();
	}

	QString path = url.path();
	if (!path.endsWith(QLatin1Char('/'))) {
		path += QLatin1Char('/');
	}
	QUrl result = url;
	result.setPath(path);
	if (!result.isValid() || result.path().contains(QStringLiteral(".."))) {
		qWarning("HoshiUpdate: invalid BaseUrl path in update.ini");
		return QUrl();
	}
	return result;
}

bool isBaseUrlUnchanged(const QUrl &baseUrl) {
	const QUrl current = loadBaseUrl();
	return baseUrl.isValid() && current.isValid() && current == baseUrl;
}

bool isSupportedPlatform() {
#if defined(Q_OS_WIN)
	return true;
#else
	return false;
#endif
}

QUrl resolveArchiveUrl(const QUrl &base, const hoshi::UpdateManifest &manifest) {
	const QString expectedFile = QStringLiteral("releases/Mumble_Hoshi_Portable_x64_v%1.zip").arg(manifest.version);
	if (manifest.file != expectedFile || base.scheme() != QLatin1String("https")
		|| !base.path().endsWith(QLatin1Char('/'))) {
		return QUrl();
	}

	const QUrl url = base.resolved(QUrl(manifest.file, QUrl::StrictMode));
	if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host() != base.host()
		|| url.port(443) != base.port(443) || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()
		|| !url.path(QUrl::FullyEncoded).startsWith(base.path(QUrl::FullyEncoded))) {
		return QUrl();
	}
	return url;
}

QString formatArchiveSize(qint64 bytes) {
	const QString mib = QString::number(static_cast<double>(bytes) / 1048576.0, 'f', 2);
	return QStringLiteral("%1 MiB（%2 字节）").arg(mib, QString::number(bytes));
}

bool isLinkOrReparsePoint(const QString &path) {
	if (QFileInfo(path).isSymLink()) {
		return true;
	}
#if defined(Q_OS_WIN)
	const DWORD attrs = GetFileAttributesW(reinterpret_cast< LPCWSTR >(path.utf16()));
	if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
		return true;
	}
#endif
	return false;
}

bool removeLinkEntry(const QString &path) {
	if (QDir().rmdir(path)) {
		return true;
	}
	return QFile::remove(path);
}

bool removeDirectoryTreeNoFollow(const QString &dirPath, int depth = 0) {
	if (isLinkOrReparsePoint(dirPath)) {
		return removeLinkEntry(dirPath);
	}
	QDir dir(dirPath);
	if (!dir.exists()) {
		return true;
	}
	if (depth > MAX_CLEANUP_DEPTH) {
		return false;
	}

	bool ok = true;
	const QFileInfoList entries =
		dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
	for (const QFileInfo &entry : entries) {
		const QString childPath = entry.absoluteFilePath();
		if (isLinkOrReparsePoint(childPath)) {
			if (!removeLinkEntry(childPath)) {
				ok = false;
			}
		} else if (entry.isDir()) {
			if (!removeDirectoryTreeNoFollow(childPath, depth + 1)) {
				ok = false;
			}
		} else if (depth == 0 && entry.fileName() == QLatin1String("cleanup.ok")) {
			continue;
		} else if (!QFile::remove(childPath)) {
			ok = false;
		}
	}

	if (ok && depth == 0) {
		QFile::remove(QDir(dirPath).filePath(QStringLiteral("cleanup.ok")));
	}
	if (!QDir().rmdir(dirPath)) {
		ok = false;
	}
	return ok;
}

bool writeFileBytes(const QString &path, const QByteArray &data) {
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	const qint64 written = file.write(data);
	const bool flushed   = file.flush();
	file.close();
	return written == static_cast< qint64 >(data.size()) && flushed && file.error() == QFileDevice::NoError;
}

#if defined(Q_OS_WIN)
bool copyRegularFile(const QString &source, const QString &target) {
	const QFileInfo info(source);
	if (!info.exists() || !info.isFile() || info.size() <= 0 || isLinkOrReparsePoint(source)) {
		return false;
	}
	if (QFileInfo::exists(target) && !QFile::remove(target)) {
		return false;
	}
	if (!QFile::copy(source, target)) {
		return false;
	}
	return QFileInfo(target).size() == info.size();
}
#endif

template < typename T >
void closeWidgetNow(QPointer< T > &ptr, const QObject *receiver) {
	if (!ptr) {
		return;
	}
	T *widget = ptr.data();
	ptr       = nullptr;
	QObject::disconnect(widget, nullptr, receiver, nullptr);
	widget->setAttribute(Qt::WA_DeleteOnClose, false);
	widget->close();
	delete widget;
}

bool checkContentLengthWithin(QNetworkReply *reply, qint64 limit, bool exact) {
	const QVariant value = reply->header(QNetworkRequest::ContentLengthHeader);
	if (!value.isValid()) {
		return true;
	}
	bool ok              = false;
	const qint64 declared = value.toLongLong(&ok);
	if (!ok || declared <= 0) {
		return false;
	}
	return exact ? (declared == limit) : (declared <= limit);
}

} // namespace

namespace hoshi {

HoshiUpdateClient::HoshiUpdateClient(MainWindow *window) : QObject(window), m_window(window) {
	m_nam = nullptr;
}

HoshiUpdateClient::~HoshiUpdateClient() {
	m_startupTimer.stop();
	m_periodicTimer.stop();
	detachActiveReply();
	if (m_archiveFile) {
		m_archiveFile->close();
		m_archiveFile.reset();
	}
	closeProgressDialog();
	closeWidgetNow(m_promptBox, this);
	closeWidgetNow(m_infoBox, this);
	if (m_stagingDir) {
		m_stagingDir->setAutoRemove(true);
		m_stagingDir.reset();
	}
}

void HoshiUpdateClient::start() {
	if (m_started || !m_window || !Global::get().portable || !isSupportedPlatform()) {
		return;
	}
	cleanupOldStagingDirs();
	m_baseUrl = loadBaseUrl();
	if (m_baseUrl.isEmpty() || !m_baseUrl.isValid()) {
		m_baseUrl = QUrl();
		return;
	}
	m_started = true;
	loadSettings();
	m_nam = new QNetworkAccessManager(this);
	m_nam->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
	setupMenu();

	m_timeoutTimer.setSingleShot(true);
	connect(&m_timeoutTimer, &QTimer::timeout, this, [this]() {
		QNetworkReply *reply = m_reply;
		if (reply) {
			m_abortReason = QStringLiteral("网络请求超时，请稍后重试。");
			reply->abort();
		}
	});

	m_startupTimer.setSingleShot(true);
	connect(&m_startupTimer, &QTimer::timeout, this, [this]() {
		if (m_autoCheck) {
			checkForUpdate(false);
		}
	});
	connect(&m_periodicTimer, &QTimer::timeout, this, [this]() {
		if (m_autoCheck) {
			checkForUpdate(false);
		}
	});
	m_startupTimer.start(STARTUP_DELAY_MS);
	m_periodicTimer.start(PERIODIC_INTERVAL_MS);
}

void HoshiUpdateClient::setupMenu() {
	if (!m_window) {
		return;
	}
	QMenu *helpMenu = m_window->findChild< QMenu * >(QStringLiteral("qmHelp"));
	if (!helpMenu) {
		qWarning("HoshiUpdate: MainWindow help menu qmHelp not found");
		return;
	}

	helpMenu->addSeparator();
	QAction *checkAction = helpMenu->addAction(QStringLiteral("检查更新..."));
	checkAction->setObjectName(QStringLiteral("qaHoshiCheckUpdate"));
	connect(checkAction, &QAction::triggered, this, [this]() {
		checkForUpdate(true);
	});

	QAction *autoAction = helpMenu->addAction(QStringLiteral("自动检查更新"));
	autoAction->setObjectName(QStringLiteral("qaHoshiAutoCheck"));
	autoAction->setCheckable(true);
	autoAction->setChecked(m_autoCheck);
	connect(autoAction, &QAction::toggled, this, [this](bool checked) {
		m_autoCheck = checked;
		persistSettings();
	});
}

void HoshiUpdateClient::loadSettings() {
	QSettings ini(settingsIniPath(), QSettings::IniFormat);
	ini.beginGroup(QStringLiteral("Update"));
	m_autoCheck   = ini.value(QStringLiteral("AutoCheck"), true).toBool();
	m_skipVersion = ini.value(QStringLiteral("SkipVersion")).toString();
	ini.endGroup();
}

void HoshiUpdateClient::persistSettings() {
	QDir().mkpath(QDir(portableRootPath()).filePath(QStringLiteral("Data")));
	QSettings ini(settingsIniPath(), QSettings::IniFormat);
	ini.beginGroup(QStringLiteral("Update"));
	ini.setValue(QStringLiteral("AutoCheck"), m_autoCheck);
	ini.setValue(QStringLiteral("SkipVersion"), m_skipVersion);
	ini.endGroup();
	ini.sync();
}

void HoshiUpdateClient::cleanupOldStagingDirs() {
	QDir rootDir(portableRootPath());
	const QString canonicalRoot = rootDir.canonicalPath();
	if (canonicalRoot.isEmpty()) {
		return;
	}

	const QRegularExpression namePattern(QStringLiteral("^\\.hoshi-update-[A-Za-z0-9]{6}$"));
	const QStringList filters{ QStringLiteral(".hoshi-update-??????") };
	const QFileInfoList candidates = rootDir.entryInfoList(
		filters, QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);

	for (const QFileInfo &entry : candidates) {
		const QString name = entry.fileName();
		if (!namePattern.match(name).hasMatch()) {
			continue;
		}
		const QString path = entry.absoluteFilePath();
		if (isLinkOrReparsePoint(path) || !QFileInfo(path).isDir()) {
			continue;
		}
		const QString canonicalEntry = QFileInfo(path).canonicalFilePath();
		if (canonicalEntry.isEmpty() || QDir(canonicalEntry).dirName() != name
			|| QFileInfo(canonicalEntry).absoluteDir().canonicalPath() != canonicalRoot) {
			continue;
		}
		if (m_stagingDir && QDir(m_stagingDir->path()).absolutePath() == QDir(path).absolutePath()) {
			continue;
		}
		const QString markerPath = QDir(path).filePath(QStringLiteral("cleanup.ok"));
		const QFileInfo marker(markerPath);
		if (!marker.exists() || !marker.isFile() || isLinkOrReparsePoint(markerPath)) {
			continue;
		}
		removeDirectoryTreeNoFollow(path);
	}
}

QNetworkRequest HoshiUpdateClient::buildRequest(const QUrl &url) const {
	QNetworkRequest request(url);
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
	request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
	request.setTransferTimeout(std::chrono::milliseconds(STALL_TIMEOUT_MS));
	QSslConfiguration sslConfig = QSslConfiguration::defaultConfiguration();
	sslConfig.setProtocol(QSsl::TlsV1_2OrLater);
	sslConfig.setPeerVerifyMode(QSslSocket::VerifyPeer);
	request.setSslConfiguration(sslConfig);
	return request;
}

void HoshiUpdateClient::checkForUpdate(bool manual) {
	if (!m_started || m_quitRequested || !m_window) {
		return;
	}
	if (m_promptBox) {
		if (manual) {
			m_promptBox->show();
			m_promptBox->raise();
			m_promptBox->activateWindow();
		}
		return;
	}
	if (m_state != State::Idle) {
		if (manual) {
			showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("正在检查更新或下载更新，请稍候。"), false);
		}
		return;
	}
	if (!m_nam || !isBaseUrlUnchanged(m_baseUrl)) {
		if (manual) {
			showMessage(QStringLiteral("Hoshi 更新"),
						QStringLiteral("更新源配置已缺失或更改。请在程序目录的 update.ini 中设置有效的 HTTPS BaseUrl，然后重启客户端。"),
						true);
		}
		return;
	}

	m_manual      = manual;
	m_abortReason.clear();
	m_manifestJson.clear();
	m_manifestSig.clear();
	m_manifest = UpdateManifest{};
	m_state    = State::FetchingManifest;

	const QUrl url = QUrl(m_baseUrl.toString() + QStringLiteral("version.json"));
	QNetworkReply *reply = m_nam->get(buildRequest(url));
	m_reply = reply;
	m_maxResponseBytes = MAX_MANIFEST_BYTES;

	connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList< QSslError > &) {
		if (reply != m_reply) {
			return;
		}
		if (m_abortReason.isEmpty()) {
			m_abortReason = QStringLiteral("HTTPS 证书验证失败。");
		}
		reply->abort();
	});
	connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
		if (reply != m_reply || m_state != State::FetchingManifest) {
			return;
		}
		const QByteArray chunk = reply->readAll();
		if (chunk.size() > m_maxResponseBytes - m_manifestJson.size()) {
			if (m_abortReason.isEmpty()) {
				m_abortReason = QStringLiteral("version.json 超过 64 KiB 大小限制。");
			}
			reply->abort();
			return;
		}
		m_manifestJson.append(chunk);
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		handleManifestReply(reply);
	});
	m_timeoutTimer.start(MANIFEST_TIMEOUT_MS);

	QTimer::singleShot(0, this, [this, reply]() {
		if (reply != m_reply || m_state != State::FetchingManifest) {
			return;
		}
		if (!checkContentLengthWithin(reply, MAX_MANIFEST_BYTES, false)) {
			if (m_abortReason.isEmpty()) {
				m_abortReason = QStringLiteral("服务器声明的 version.json 大小超出限制。");
			}
			reply->abort();
		}
	});
}

void HoshiUpdateClient::handleManifestReply(QNetworkReply *reply) {
	if (reply != m_reply || m_state != State::FetchingManifest) {
		return;
	}
	const QByteArray tail = reply->readAll();
	if (!tail.isEmpty() && m_abortReason.isEmpty()) {
		if (tail.size() > MAX_MANIFEST_BYTES - m_manifestJson.size()) {
			m_abortReason = QStringLiteral("version.json 超过 64 KiB 大小限制。");
		} else {
			m_manifestJson.append(tail);
		}
	}

	const int httpStatus       = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const bool netOk           = (reply->error() == QNetworkReply::NoError);
	const QString netError     = reply->errorString();
	const QString abortReason  = m_abortReason;
	detachActiveReply();

	if (!abortReason.isEmpty()) {
		failCurrentOperation(abortReason, false);
		return;
	}
	if (!netOk) {
		failCurrentOperation(QStringLiteral("无法获取更新信息：%1").arg(netError), false);
		return;
	}
	if (httpStatus != 200) {
		failCurrentOperation(QStringLiteral("更新服务器返回异常状态码（HTTP %1）。").arg(httpStatus), false);
		return;
	}
	if (m_manifestJson.isEmpty() || m_manifestJson.startsWith(QByteArray("\xEF\xBB\xBF", 3))) {
		failCurrentOperation(QStringLiteral("version.json 为空或包含 BOM，不符合协议要求。"), false);
		return;
	}

	fetchSignature();
}

void HoshiUpdateClient::fetchSignature() {
	m_manifestSig.clear();
	m_abortReason.clear();
	m_state = State::FetchingSignature;

	const QUrl url = QUrl(m_baseUrl.toString() + QStringLiteral("version.json.sig"));
	if (!isBaseUrlUnchanged(m_baseUrl)) {
		failCurrentOperation(
			QStringLiteral("更新源配置已缺失或更改。请在程序目录的 update.ini 中设置有效的 HTTPS BaseUrl，然后重启客户端。"),
			false);
		return;
	}
	QNetworkReply *reply = m_nam->get(buildRequest(url));
	m_reply = reply;
	m_maxResponseBytes = EXPECTED_SIG_BYTES;

	connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList< QSslError > &) {
		if (reply != m_reply) {
			return;
		}
		if (m_abortReason.isEmpty()) {
			m_abortReason = QStringLiteral("HTTPS 证书验证失败。");
		}
		reply->abort();
	});
	connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
		if (reply != m_reply || m_state != State::FetchingSignature) {
			return;
		}
		const QByteArray chunk = reply->readAll();
		if (chunk.size() > m_maxResponseBytes - m_manifestSig.size()) {
			if (m_abortReason.isEmpty()) {
				m_abortReason = QStringLiteral("version.json.sig 超过大小限制。");
			}
			reply->abort();
			return;
		}
		m_manifestSig.append(chunk);
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		handleSignatureReply(reply);
	});
	m_timeoutTimer.start(MANIFEST_TIMEOUT_MS);

	QTimer::singleShot(0, this, [this, reply]() {
		if (reply != m_reply || m_state != State::FetchingSignature) {
			return;
		}
		if (!checkContentLengthWithin(reply, EXPECTED_SIG_BYTES, false)) {
			if (m_abortReason.isEmpty()) {
				m_abortReason = QStringLiteral("服务器声明的签名大小超出限制。");
			}
			reply->abort();
		}
	});
}

void HoshiUpdateClient::handleSignatureReply(QNetworkReply *reply) {
	if (reply != m_reply || m_state != State::FetchingSignature) {
		return;
	}
	const QByteArray tail = reply->readAll();
	if (!tail.isEmpty() && m_abortReason.isEmpty()) {
		if (tail.size() > EXPECTED_SIG_BYTES - m_manifestSig.size()) {
			m_abortReason = QStringLiteral("version.json.sig 超过大小限制。");
		} else {
			m_manifestSig.append(tail);
		}
	}

	const int httpStatus      = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const bool netOk          = (reply->error() == QNetworkReply::NoError);
	const QString netError    = reply->errorString();
	const QString abortReason = m_abortReason;
	detachActiveReply();

	if (!abortReason.isEmpty()) {
		failCurrentOperation(abortReason, false);
		return;
	}
	if (!netOk) {
		failCurrentOperation(QStringLiteral("无法获取更新签名：%1").arg(netError), false);
		return;
	}
	if (httpStatus != 200) {
		failCurrentOperation(QStringLiteral("签名服务器返回异常状态码（HTTP %1）。").arg(httpStatus), false);
		return;
	}
	if (m_manifestSig.size() != EXPECTED_SIG_BYTES) {
		failCurrentOperation(QStringLiteral("更新签名长度不正确（必须为 64 字节）。"), false);
		return;
	}

	UpdateManifest parsed;
	QString error;
	if (!verifyManifest(m_manifestJson, m_manifestSig, parsed, error)) {
		failCurrentOperation(QStringLiteral("更新清单验签或解析失败：%1").arg(error), false);
		return;
	}
	if (parsed.size < 1 || parsed.size > MAX_ARCHIVE_BYTES || !resolveArchiveUrl(m_baseUrl, parsed).isValid()) {
		failCurrentOperation(QStringLiteral("更新清单中的大小或文件路径不符合协议要求。"), false);
		return;
	}

	m_manifest = parsed;
	const QString currentVersion = hoshiClientVersion();
	if (!isNewerVersion(m_manifest.version, currentVersion)) {
		const bool wasManual = m_manual;
		resetOperation(true);
		if (wasManual) {
			showMessage(QStringLiteral("Hoshi 更新"),
						QStringLiteral("当前已是最新版本（%1）。").arg(currentVersion), false);
		}
		return;
	}

	if (!m_manual && !m_manifest.forceUpdate && !m_skipVersion.isEmpty() && m_skipVersion == m_manifest.version) {
		resetOperation(true);
		return;
	}

	m_state = State::Idle;
	showUpdatePrompt();
}

void HoshiUpdateClient::showUpdatePrompt() {
	if (!m_window || m_promptBox) {
		return;
	}

	QString changelog = m_manifest.changelog.join(QStringLiteral("\n"));
	if (changelog.isEmpty()) {
		changelog = QStringLiteral("（无）");
	}
	const QString text =
		QStringLiteral("发现新版本：%1\n当前版本：%2\n更新包大小：%3\n\n更新日志：\n%4")
			.arg(m_manifest.version, hoshiClientVersion(), formatArchiveSize(m_manifest.size), changelog);

	QMessageBox *box = new QMessageBox(QMessageBox::Information, QStringLiteral("Hoshi 更新"), text,
									   QMessageBox::NoButton, m_window);
	box->setTextFormat(Qt::PlainText);
	box->setTextInteractionFlags(Qt::TextSelectableByMouse);
	box->setWindowModality(Qt::NonModal);
	box->setModal(false);
	box->setAttribute(Qt::WA_DeleteOnClose, true);

	QPushButton *updateBtn =
		qobject_cast< QPushButton * >(box->addButton(QStringLiteral("立即更新"), QMessageBox::AcceptRole));
	QPushButton *laterBtn =
		qobject_cast< QPushButton * >(box->addButton(QStringLiteral("稍后"), QMessageBox::RejectRole));
	QPushButton *skipBtn   = nullptr;
	if (!m_manifest.forceUpdate) {
		skipBtn = qobject_cast< QPushButton * >(box->addButton(QStringLiteral("跳过此版本"), QMessageBox::DestructiveRole));
	}
	if (updateBtn) {
		box->setDefaultButton(updateBtn);
	}
	if (laterBtn) {
		box->setEscapeButton(laterBtn);
	}
	m_promptBox = box;

	connect(box, &QDialog::finished, this, [this, box, updateBtn, skipBtn](int) {
		if (box != m_promptBox.data()) {
			return;
		}
		QAbstractButton *clickedButton = box->clickedButton();
		m_promptBox                    = nullptr;
		if (updateBtn && clickedButton == updateBtn) {
			startDownload();
		} else if (skipBtn && clickedButton == skipBtn) {
			m_skipVersion = m_manifest.version;
			persistSettings();
		} else {
			m_manual = false;
		}
	});

	box->show();
}

void HoshiUpdateClient::startDownload() {
	if (m_state != State::Idle || m_quitRequested) {
		return;
	}
	const QString appFileName = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
	const bool hasPortableIni = QFileInfo::exists(QDir(portableRootPath()).filePath(QStringLiteral("portable.ini")));
	if (appFileName.compare(QStringLiteral("Mumble_Hoshi.exe"), Qt::CaseInsensitive) != 0 || !hasPortableIni) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"),
					QStringLiteral("当前不是完整的便携版运行环境，无法执行更新。\n请恢复便携版原始文件（Mumble_Hoshi.exe 和 portable.ini）后重试，更新程序需要这两个文件。"),
					true);
		return;
	}
	if (!m_nam || !isBaseUrlUnchanged(m_baseUrl)) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"),
					QStringLiteral("更新源配置已缺失或更改。请在程序目录的 update.ini 中设置有效的 HTTPS BaseUrl，然后重启客户端。"),
					true);
		return;
	}
	const QUrl archiveUrl = resolveArchiveUrl(m_baseUrl, m_manifest);
	if (!archiveUrl.isValid() || m_manifest.size < 1 || m_manifest.size > MAX_ARCHIVE_BYTES) {
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("更新包地址或大小不合法。"), true);
		return;
	}

	if (m_stagingDir) {
		m_stagingDir.reset();
	}
	auto staging = std::make_unique< QTemporaryDir >(
		QDir(portableRootPath()).filePath(QStringLiteral(".hoshi-update-XXXXXX")));
	if (!staging->isValid()) {
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("无法创建更新临时目录，请检查目录写入权限。"), true);
		return;
	}

	QDir stagingDir(staging->path());
	// cleanup.ok is written solely by HoshiUpdater after completion or a clean rollback.
	const bool filesOk =
		writeFileBytes(stagingDir.filePath(QStringLiteral("version.json")), m_manifestJson)
		&& writeFileBytes(stagingDir.filePath(QStringLiteral("version.json.sig")), m_manifestSig);
	if (!filesOk) {
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("无法写入更新临时文件。"), true);
		return;
	}
	m_stagingDir = std::move(staging);

	m_archiveFile = std::make_unique< QFile >(m_stagingDir->filePath(QStringLiteral("update.zip")));
	if (!m_archiveFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("无法创建更新包临时文件。"), true);
		return;
	}

	m_state = State::Downloading;
	m_downloadedBytes = 0;
	m_abortReason.clear();

	closeProgressDialog();
	QProgressDialog *dlg = new QProgressDialog(
		QStringLiteral("正在下载更新 v%1 ...").arg(m_manifest.version), QStringLiteral("取消"), 0, 100, m_window);
	dlg->setWindowTitle(QStringLiteral("下载 Hoshi 更新"));
	dlg->setWindowModality(Qt::NonModal);
	dlg->setModal(false);
	dlg->setMinimumDuration(0);
	dlg->setAutoClose(false);
	dlg->setAutoReset(false);
	dlg->setAttribute(Qt::WA_DeleteOnClose, true);
	m_progressDialog = dlg;
	connect(dlg, &QProgressDialog::canceled, this, [this, dlg]() {
		if (dlg != m_progressDialog.data()) {
			return;
		}
		cancelDownload();
	});
	dlg->setValue(0);
	dlg->show();

	QNetworkReply *reply = m_nam->get(buildRequest(archiveUrl));
	m_reply              = reply;
	m_maxResponseBytes   = m_manifest.size;

	connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList< QSslError > &) {
		if (reply != m_reply) {
			return;
		}
		if (m_abortReason.isEmpty()) {
			m_abortReason = QStringLiteral("HTTPS 证书验证失败。");
		}
		reply->abort();
	});
	connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
		handleArchiveReadyRead(reply);
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		handleArchiveFinished(reply);
	});
	m_timeoutTimer.start(ARCHIVE_TIMEOUT_MS);

	QTimer::singleShot(0, this, [this, reply]() {
		if (reply != m_reply || m_state != State::Downloading) {
			return;
		}
		if (!checkContentLengthWithin(reply, m_manifest.size, true)) {
			if (m_abortReason.isEmpty()) {
				m_abortReason = QStringLiteral("服务器返回的文件大小与更新清单不一致。");
			}
			reply->abort();
		}
	});
}

void HoshiUpdateClient::handleArchiveReadyRead(QNetworkReply *reply) {
	if (reply != m_reply || m_state != State::Downloading) {
		return;
	}
	const QByteArray data = reply->readAll();
	if (data.isEmpty()) {
		return;
	}
	if (!m_archiveFile || data.size() > m_maxResponseBytes - m_downloadedBytes) {
		if (m_abortReason.isEmpty()) {
			m_abortReason = QStringLiteral("下载数据超过更新清单声明的大小。");
		}
		reply->abort();
		return;
	}
	if (m_archiveFile->write(data) != static_cast< qint64 >(data.size())) {
		if (m_abortReason.isEmpty()) {
			m_abortReason = QStringLiteral("写入更新临时文件失败。");
		}
		reply->abort();
		return;
	}
	m_downloadedBytes += static_cast< qint64 >(data.size());
	if (m_progressDialog && m_manifest.size > 0) {
		m_progressDialog->setValue(static_cast< int >(m_downloadedBytes * 100 / m_manifest.size));
	}
}

void HoshiUpdateClient::handleArchiveFinished(QNetworkReply *reply) {
	if (reply != m_reply || m_state != State::Downloading) {
		return;
	}
	const QByteArray tail = reply->readAll();
	if (!tail.isEmpty() && m_abortReason.isEmpty()) {
		if (!m_archiveFile || tail.size() > m_maxResponseBytes - m_downloadedBytes) {
			m_abortReason = QStringLiteral("下载数据超过更新清单声明的大小。");
		} else if (m_archiveFile->write(tail) != static_cast< qint64 >(tail.size())) {
			m_abortReason = QStringLiteral("写入更新临时文件失败。");
		} else {
			m_downloadedBytes += static_cast< qint64 >(tail.size());
		}
	}

	const int httpStatus      = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const bool netOk          = (reply->error() == QNetworkReply::NoError);
	const QString netError    = reply->errorString();
	const QString abortReason = m_abortReason;

	bool fileFlushed = true;
	if (m_archiveFile) {
		fileFlushed = m_archiveFile->flush() && m_archiveFile->error() == QFileDevice::NoError;
		m_archiveFile->close();
		m_archiveFile.reset();
	}
	detachActiveReply();
	closeProgressDialog();

	const QString zipPath = m_stagingDir ? m_stagingDir->filePath(QStringLiteral("update.zip")) : QString();
	const qint64 onDiskSize = zipPath.isEmpty() ? -1 : QFileInfo(zipPath).size();

	if (!abortReason.isEmpty()) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"), abortReason, true);
		return;
	}
	if (!netOk) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("下载更新包失败：%1").arg(netError), true);
		return;
	}
	if (httpStatus != 200) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"),
					QStringLiteral("下载服务器返回异常状态码（HTTP %1）。").arg(httpStatus), true);
		return;
	}
	if (!fileFlushed || m_downloadedBytes != m_manifest.size || onDiskSize != m_manifest.size) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("更新包大小不完整或写入失败。"), true);
		return;
	}

	QString verifyError;
	if (!verifyArchive(zipPath, m_manifest, verifyError)) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("更新包校验失败：\n%1").arg(verifyError), true);
		return;
	}

	m_state = State::Idle;
	m_manual = false;
	showRestartPrompt();
}

void HoshiUpdateClient::cancelDownload() {
	if (m_state != State::Downloading) {
		closeProgressDialog();
		return;
	}
	detachActiveReply();
	resetOperation(true);
	showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("已取消本次更新下载。"), false);
}

void HoshiUpdateClient::showRestartPrompt() {
	if (!m_window || m_promptBox) {
		resetOperation(true);
		return;
	}

	const QString text = QStringLiteral("更新包 v%1 已下载并校验通过。\n\n是否立即重启客户端以完成更新？\n"
										"选择“稍后”将继续当前会话，不会自动关闭客户端。")
							 .arg(m_manifest.version);
	QMessageBox *box = new QMessageBox(QMessageBox::Question, QStringLiteral("Hoshi 更新"), text,
									   QMessageBox::NoButton, m_window);
	box->setTextFormat(Qt::PlainText);
	box->setWindowModality(Qt::NonModal);
	box->setModal(false);
	box->setAttribute(Qt::WA_DeleteOnClose, true);

	QPushButton *restartBtn =
		qobject_cast< QPushButton * >(box->addButton(QStringLiteral("立即重启并更新"), QMessageBox::AcceptRole));
	QPushButton *laterBtn =
		qobject_cast< QPushButton * >(box->addButton(QStringLiteral("稍后"), QMessageBox::RejectRole));
	if (restartBtn) {
		box->setDefaultButton(restartBtn);
	}
	if (laterBtn) {
		box->setEscapeButton(laterBtn);
	}
	m_promptBox = box;

	connect(box, &QDialog::finished, this, [this, box, restartBtn](int) {
		if (box != m_promptBox.data()) {
			return;
		}
		QAbstractButton *clickedButton = box->clickedButton();
		m_promptBox                    = nullptr;
		if (restartBtn && clickedButton == restartBtn) {
			launchHelperAndQuit();
		} else {
			resetOperation(true);
		}
	});

	box->show();
}

void HoshiUpdateClient::launchHelperAndQuit() {
#if defined(Q_OS_WIN)
	if (m_quitRequested || !m_stagingDir || !m_window) {
		return;
	}
	QDir stagingDir(m_stagingDir->path());
	const bool manifestFilesOk =
		writeFileBytes(stagingDir.filePath(QStringLiteral("version.json")), m_manifestJson)
		&& writeFileBytes(stagingDir.filePath(QStringLiteral("version.json.sig")), m_manifestSig);
	if (!manifestFilesOk) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"), QStringLiteral("更新清单临时文件写入失败，未启动更新。"), true);
		return;
	}

	const QDir rootDir(portableRootPath());
	const QStringList requiredFiles{
		QStringLiteral("HoshiUpdater.exe"),
		QStringLiteral("msvcp140.dll"),
		QStringLiteral("msvcp140_1.dll"),
		QStringLiteral("vcruntime140.dll"),
		QStringLiteral("vcruntime140_1.dll"),
	};
	for (const QString &name : requiredFiles) {
		if (!copyRegularFile(rootDir.filePath(name), stagingDir.filePath(name))) {
			resetOperation(true);
			showMessage(QStringLiteral("Hoshi 更新"),
						QStringLiteral("准备更新程序失败：无法复制 %1 到临时目录。\n更新未启动，客户端将继续运行。")
							.arg(name),
						true);
			return;
		}
	}

	const QString exePath =
		QDir::toNativeSeparators(stagingDir.absoluteFilePath(QStringLiteral("HoshiUpdater.exe")));
	const QString workDir     = QDir::toNativeSeparators(stagingDir.absolutePath());
	const QString installDir  = rootDir.absolutePath();
	const QString pidArgument = QString::number(QCoreApplication::applicationPid());
	const QString arguments   = QStringLiteral("\"%1\" \"%2\"").arg(pidArgument, installDir);

	const std::wstring exeW   = exePath.toStdWString();
	const std::wstring argsW  = arguments.toStdWString();
	const std::wstring dirW   = workDir.toStdWString();

	SHELLEXECUTEINFOW execInfo{};
	execInfo.cbSize         = static_cast< DWORD >(sizeof(SHELLEXECUTEINFOW));
	execInfo.lpFile         = exeW.c_str();
	execInfo.lpParameters   = argsW.c_str();
	execInfo.lpDirectory    = dirW.c_str();
	execInfo.nShow          = SW_HIDE;

	if (!isBaseUrlUnchanged(m_baseUrl)) {
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"),
					QStringLiteral("更新源配置已缺失或更改。请在程序目录的 update.ini 中设置有效的 HTTPS BaseUrl，然后重启客户端。"),
					true);
		return;
	}

	if (ShellExecuteExW(&execInfo) == FALSE) {
		const DWORD errorCode = GetLastError();
		resetOperation(true);
		showMessage(QStringLiteral("Hoshi 更新"),
					QStringLiteral("启动更新程序失败（系统错误码 %1）。更新未执行，客户端将继续运行。")
						.arg(static_cast< qulonglong >(errorCode)),
					true);
		return;
	}

	m_quitRequested = true;
	m_stagingDir->setAutoRemove(false);
	m_stagingDir.reset();
	m_state  = State::Idle;
	m_manual = false;
	closeWidgetNow(m_infoBox, this);
	m_window->on_qaQuit_triggered();
#endif
}

void HoshiUpdateClient::detachActiveReply() {
	m_timeoutTimer.stop();
	QNetworkReply *reply = m_reply;
	m_reply              = nullptr;
	if (!reply) {
		return;
	}
	disconnect(reply, nullptr, this, nullptr);
	if (reply->isRunning()) {
		reply->abort();
	}
	reply->deleteLater();
}

void HoshiUpdateClient::closeProgressDialog() {
	QProgressDialog *dlg = m_progressDialog.data();
	if (!dlg) {
		return;
	}
	m_progressDialog = nullptr;
	disconnect(dlg, nullptr, this, nullptr);
	dlg->setAttribute(Qt::WA_DeleteOnClose, false);
	dlg->hide();
	dlg->deleteLater();
}

void HoshiUpdateClient::resetOperation(bool removeStaging) {
	detachActiveReply();
	if (m_archiveFile) {
		m_archiveFile->close();
		m_archiveFile.reset();
	}
	closeProgressDialog();
	m_downloadedBytes = 0;
	m_abortReason.clear();
	m_manifestJson.clear();
	m_manifestSig.clear();
	m_state  = State::Idle;
	m_manual = false;
	if (removeStaging && m_stagingDir) {
		m_stagingDir->setAutoRemove(true);
		m_stagingDir.reset();
	}
}

void HoshiUpdateClient::failCurrentOperation(const QString &reason, bool forceNotify) {
	const bool shouldNotify = forceNotify || m_manual;
	qWarning("HoshiUpdate: %s", qUtf8Printable(reason));
	resetOperation(true);
	if (shouldNotify) {
		showMessage(QStringLiteral("Hoshi 更新"), reason, true);
	}
}

void HoshiUpdateClient::showMessage(const QString &title, const QString &text, bool warning) {
	if (!m_window) {
		return;
	}
	if (!m_infoBox) {
		QMessageBox *box = new QMessageBox(warning ? QMessageBox::Warning : QMessageBox::Information, title, text,
										   QMessageBox::Close, m_window);
		box->setTextFormat(Qt::PlainText);
		box->setTextInteractionFlags(Qt::TextSelectableByMouse);
		box->setWindowModality(Qt::NonModal);
		box->setModal(false);
		box->setDefaultButton(QMessageBox::Close);
		box->setEscapeButton(QMessageBox::Close);
		m_infoBox = box;
	} else {
		m_infoBox->setIcon(warning ? QMessageBox::Warning : QMessageBox::Information);
		m_infoBox->setWindowTitle(title);
		m_infoBox->setText(text);
	}
	m_infoBox->show();
	m_infoBox->raise();
	m_infoBox->activateWindow();
}

} // namespace hoshi
