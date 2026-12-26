// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "HoshiClientVersion.h"
#include "HoshiUpdateManifest.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QLockFile>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QtCore/private/qzipreader_p.h>

#include <windows.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace {

constexpr qint64 kMaxManifestSize = 64 * 1024;
constexpr qint64 kMaxArchiveSize = 268435456;
constexpr qint64 kMaxEntryUncompressedSize = 512LL * 1024 * 1024;
constexpr qint64 kMaxTotalUncompressedSize = 1024LL * 1024 * 1024;
constexpr qsizetype kMaxEntryCount = 4096;
constexpr qsizetype kMaxRelativePathLength = 220;
constexpr ULONGLONG kParentExitTimeoutMs = 30000;

const QString kTempDirPrefix = QStringLiteral(".hoshi-update-");
const QString kArchiveRoot = QStringLiteral("Mumble_Hoshi_Portable_x64/");

class UpdateLogger {
public:
	void setPath(const QString &path) {
		m_path = path;
	}

	QString path() const {
		return m_path;
	}

	void write(const QString &message) const {
		if (m_path.isEmpty()) {
			return;
		}
		QFile file(m_path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
			return;
		}
		const QString line = QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + message
			+ QLatin1Char('\n');
		file.write(line.toUtf8());
		file.close();
	}

private:
	QString m_path;
};

struct ArchiveEntry {
	QString originalName;
	QString relativePath;
	qint64 size = 0;
	bool isDir = false;
};

struct InstallRecord {
	QString relativePath;
	bool hadOriginal = false;
	QString backupPath;
};

bool isAsciiDigit(QChar ch) {
	return ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
}

bool isAsciiAlpha(QChar ch) {
	return (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'));
}

std::wstring nativePath(const QString &path) {
	return QDir::toNativeSeparators(QDir::cleanPath(path)).toStdWString();
}

DWORD fileAttributes(const QString &path) {
	const std::wstring wide = nativePath(path);
	return GetFileAttributesW(wide.c_str());
}

bool isReparseOrSymlink(const QString &path) {
	const DWORD attributes = fileAttributes(path);
	if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
		return true;
	}
	return QFileInfo(path).isSymLink();
}

QString winErrorText(const QString &action, DWORD code) {
	return QStringLiteral("%1（系统错误码 %2）").arg(action).arg(static_cast<qulonglong>(code));
}

bool isValidTempDirName(const QString &name) {
	if (!name.startsWith(kTempDirPrefix)) {
		return false;
	}
	const QString suffix = name.mid(kTempDirPrefix.size());
	if (suffix.size() != 6) {
		return false;
	}
	for (const QChar ch : suffix) {
		if (!isAsciiDigit(ch) && !isAsciiAlpha(ch)) {
			return false;
		}
	}
	return true;
}

bool isReservedDosName(const QString &segment) {
	QString base = segment;
	const qsizetype dot = base.indexOf(QLatin1Char('.'));
	if (dot >= 0) {
		base = base.left(dot);
	}
	const QString upper = base.toUpper();
	if (upper == QLatin1String("CON") || upper == QLatin1String("PRN") || upper == QLatin1String("AUX")
		|| upper == QLatin1String("NUL")) {
		return true;
	}
	if (upper.size() == 4 && (upper.startsWith(QLatin1String("COM")) || upper.startsWith(QLatin1String("LPT")))) {
		const QChar digit = upper.at(3);
		return digit >= QLatin1Char('1') && digit <= QLatin1Char('9');
	}
	return false;
}

bool isSafeSegment(const QString &segment) {
	if (segment.isEmpty() || segment.size() > 100 || segment == QLatin1String(".") || segment == QLatin1String("..")) {
		return false;
	}
	if (segment.endsWith(QLatin1Char('.')) || segment.endsWith(QLatin1Char(' '))) {
		return false;
	}
	if (isReservedDosName(segment)) {
		return false;
	}
	for (const QChar ch : segment) {
		const char16_t code = ch.unicode();
		if (code < 0x20 || code == 0x7F || ch == QLatin1Char('<') || ch == QLatin1Char('>')
			|| ch == QLatin1Char(':') || ch == QLatin1Char('"') || ch == QLatin1Char('|')
			|| ch == QLatin1Char('?') || ch == QLatin1Char('*') || ch == QLatin1Char('/')
			|| ch == QLatin1Char('\\')) {
			return false;
		}
	}
	return true;
}

bool isPluginDllName(const QString &fileName) {
	if (!fileName.endsWith(QStringLiteral(".dll"))) {
		return false;
	}
	const QString stem = fileName.left(fileName.size() - 4);
	if (stem.isEmpty() || stem.size() > 64 || (!isAsciiAlpha(stem.at(0)) && !isAsciiDigit(stem.at(0)))) {
		return false;
	}
	for (const QChar ch : stem) {
		if (!isAsciiAlpha(ch) && !isAsciiDigit(ch) && ch != QLatin1Char('_') && ch != QLatin1Char('-')) {
			return false;
		}
	}
	return true;
}

bool isAllowedFilePath(const QString &rel) {
	static const QSet<QString> rootFiles = {
		QStringLiteral("Mumble_Hoshi.exe"),
		QStringLiteral("HoshiUpdater.exe"),
		QStringLiteral("portable.ini"),
		QStringLiteral("README.txt"),
		QStringLiteral("LICENSE"),
		QStringLiteral("speexdsp.dll"),
		QStringLiteral("rnnoise.dll"),
		QStringLiteral("msvcp140.dll"),
		QStringLiteral("msvcp140_1.dll"),
		QStringLiteral("vcruntime140.dll"),
		QStringLiteral("vcruntime140_1.dll"),
	};
	if (rootFiles.contains(rel)) {
		return true;
	}

	static const QSet<QString> overlayFiles = {
		QStringLiteral("mumble_ol.dll"),
		QStringLiteral("mumble_ol_x64.dll"),
		QStringLiteral("mumble_ol_helper.exe"),
		QStringLiteral("mumble_ol_helper_x64.exe"),
	};
	if (rel.startsWith(QStringLiteral("Overlay/"))) {
		const QString name = rel.mid(QStringLiteral("Overlay/").size());
		return !name.contains(QLatin1Char('/')) && overlayFiles.contains(name);
	}

	if (rel.startsWith(QStringLiteral("Plugins/"))) {
		const QString name = rel.mid(QStringLiteral("Plugins/").size());
		return !name.contains(QLatin1Char('/')) && isPluginDllName(name);
	}

	static const QSet<QString> licenseFiles = {
		QStringLiteral("Mumble.rtf"),
		QStringLiteral("gpl.txt"),
		QStringLiteral("lgpl.txt"),
		QStringLiteral("portaudio.txt"),
		QStringLiteral("qt.txt"),
		QStringLiteral("speex.txt"),
	};
	if (rel.startsWith(QStringLiteral("Licenses/"))) {
		const QString name = rel.mid(QStringLiteral("Licenses/").size());
		return !name.contains(QLatin1Char('/')) && licenseFiles.contains(name);
	}

	return rel == QStringLiteral("SoundPacks/Discord/user_join.wav")
		|| rel == QStringLiteral("SoundPacks/Discord/user_leave.wav");
}

bool isAllowedDirPath(const QString &rel) {
	static const QSet<QString> allowedDirs = {
		QStringLiteral("Data"),
		QStringLiteral("Themes"),
		QStringLiteral("SoundPacks"),
		QStringLiteral("SoundPacks/Discord"),
		QStringLiteral("Overlay"),
		QStringLiteral("Plugins"),
		QStringLiteral("Licenses"),
	};
	return allowedDirs.contains(rel);
}

bool isLowerHexSha256(const QByteArray &data) {
	if (data.size() != 64) {
		return false;
	}
	for (const char ch : data) {
		const bool digit = ch >= '0' && ch <= '9';
		const bool alpha = ch >= 'a' && ch <= 'f';
		if (!digit && !alpha) {
			return false;
		}
	}
	return true;
}

bool readFileBounded(const QString &path, qint64 minSize, qint64 maxSize, QByteArray &out, QString &error) {
	const QFileInfo info(path);
	if (!info.exists() || !info.isFile() || isReparseOrSymlink(path)) {
		error = QStringLiteral("输入文件不存在或不是普通文件");
		return false;
	}
	if (info.size() < minSize || info.size() > maxSize) {
		error = QStringLiteral("输入文件大小超出允许范围");
		return false;
	}

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		error = QStringLiteral("无法读取输入文件");
		return false;
	}
	const qint64 openedSize = file.size();
	if (openedSize < minSize || openedSize > maxSize) {
		error = QStringLiteral("输入文件在读取前大小发生变化");
		return false;
	}
	const QByteArray data = file.readAll();
	const bool ok = file.error() == QFileDevice::NoError && data.size() == openedSize
		&& QFileInfo(path).size() == openedSize;
	file.close();
	if (!ok) {
		error = QStringLiteral("读取输入文件时发生错误或文件被并发修改");
		return false;
	}
	out = data;
	return true;
}

bool parsePid(const QString &text, DWORD currentPid, DWORD &pid, QString &error) {
	if (text.isEmpty() || text.size() > 10) {
		error = QStringLiteral("父进程 PID 参数无效");
		return false;
	}
	for (const QChar ch : text) {
		if (!isAsciiDigit(ch)) {
			error = QStringLiteral("父进程 PID 参数无效");
			return false;
		}
	}
	bool ok = false;
	const qulonglong value = text.toULongLong(&ok);
	if (!ok || value == 0 || value > 4294967295ULL || static_cast<DWORD>(value) == currentPid) {
		error = QStringLiteral("父进程 PID 超出有效范围");
		return false;
	}
	pid = static_cast<DWORD>(value);
	return true;
}

bool waitForParentExit(DWORD pid, QString &error) {
	const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, pid);
	if (!handle) {
		const DWORD code = GetLastError();
		if (code == ERROR_INVALID_PARAMETER) {
			return true;
		}
		error = winErrorText(QStringLiteral("无法检查父进程状态"), code);
		return false;
	}

	const ULONGLONG deadline = GetTickCount64() + kParentExitTimeoutMs;
	DWORD waitResult = WAIT_TIMEOUT;
	while (true) {
		const ULONGLONG now = GetTickCount64();
		if (now >= deadline) {
			waitResult = WaitForSingleObject(handle, 0);
			break;
		}
		const ULONGLONG remaining = deadline - now;
		const DWORD slice = remaining > 200 ? 200 : static_cast<DWORD>(remaining);
		waitResult = WaitForSingleObject(handle, slice);
		if (waitResult != WAIT_TIMEOUT) {
			break;
		}
	}
	const DWORD lastError = GetLastError();
	CloseHandle(handle);

	if (waitResult == WAIT_OBJECT_0) {
		return true;
	}
	if (waitResult == WAIT_TIMEOUT) {
		error = QStringLiteral("等待原客户端退出超时，请手动退出客户端后重试");
	} else {
		error = winErrorText(QStringLiteral("等待父进程退出失败"), lastError);
	}
	return false;
}

bool inspectArchive(QZipReader &reader, QList<ArchiveEntry> &entries, QString &error) {
	if (!reader.isReadable() || reader.status() != QZipReader::NoError) {
		error = QStringLiteral("ZIP 归档不可读或格式损坏");
		return false;
	}

	const QList<QZipReader::FileInfo> infos = reader.fileInfoList();
	if (infos.isEmpty() || infos.size() > kMaxEntryCount || reader.status() != QZipReader::NoError) {
		error = QStringLiteral("ZIP 条目数量异常或读取失败");
		return false;
	}

	QSet<QString> seenPaths;
	QSet<QString> filePaths;
	qint64 totalSize = 0;

	for (const QZipReader::FileInfo &info : infos) {
		const bool isDir = info.isDir != 0;
		const bool isFile = info.isFile != 0;
		if (!info.isValid() || info.isSymLink || isDir == isFile) {
			error = QStringLiteral("ZIP 包含符号链接、特殊条目或类型冲突");
			return false;
		}

		const QString fullPath = info.filePath;
		if (fullPath.size() > kMaxRelativePathLength + kArchiveRoot.size() || !fullPath.startsWith(kArchiveRoot)
			|| fullPath.contains(QLatin1Char('\\'))) {
			error = QStringLiteral("ZIP 条目路径不在规定根目录下或包含非法字符");
			return false;
		}
		for (const QChar ch : fullPath) {
			if (ch.unicode() < 0x20 || ch.unicode() == 0x7F || ch == QLatin1Char(':')) {
				error = QStringLiteral("ZIP 条目路径包含控制字符或盘符/数据流分隔符");
				return false;
			}
		}

		QString rel = fullPath.mid(kArchiveRoot.size());
		const bool trailingSlash = rel.endsWith(QLatin1Char('/'));
		if (trailingSlash) {
			rel.chop(1);
		}
		if (rel.isEmpty()) {
			if (!isDir || trailingSlash == false) {
				error = QStringLiteral("ZIP 根目录条目类型无效");
				return false;
			}
		} else {
			const QStringList segments = rel.split(QLatin1Char('/'), Qt::KeepEmptyParts);
			if (segments.isEmpty() || segments.size() > 6 || rel.size() > kMaxRelativePathLength) {
				error = QStringLiteral("ZIP 条目路径层级或长度超限");
				return false;
			}
			for (const QString &segment : segments) {
				if (!isSafeSegment(segment)) {
					error = QStringLiteral("ZIP 条目包含不安全路径段");
					return false;
				}
			}
			if (isDir) {
				if (!isAllowedDirPath(rel)) {
					error = QStringLiteral("ZIP 包含不允许的目录条目");
					return false;
				}
			} else if (!isAllowedFilePath(rel)) {
				error = QStringLiteral("ZIP 包含不在发行白名单中的文件");
				return false;
			}
		}

		if (info.size < 0) {
			error = QStringLiteral("ZIP 条目大小无效");
			return false;
		}
		if (isFile && trailingSlash) {
			error = QStringLiteral("ZIP 文件条目带目录结尾斜杠");
			return false;
		}
		if (isDir && info.size != 0) {
			error = QStringLiteral("ZIP 目录条目大小非零");
			return false;
		}
		if (isFile && (info.size <= 0 || info.size > kMaxEntryUncompressedSize)) {
			error = QStringLiteral("ZIP 文件条目大小超出允许范围或为空文件");
			return false;
		}
		totalSize += info.size;
		if (totalSize > kMaxTotalUncompressedSize) {
			error = QStringLiteral("ZIP 解压后总大小超过限制");
			return false;
		}

		const QString collisionKey = rel.toLower();
		if (seenPaths.contains(collisionKey)) {
			error = QStringLiteral("ZIP 包含重复或仅大小写不同的条目路径");
			return false;
		}
		seenPaths.insert(collisionKey);

		ArchiveEntry entry;
		entry.originalName = info.filePath;
		entry.relativePath = rel;
		entry.size = info.size;
		entry.isDir = isDir;
		entries.append(entry);
		if (!isDir) {
			filePaths.insert(collisionKey);
		}
	}

	for (const QString &fileKey : std::as_const(filePaths)) {
		const QStringList parts = fileKey.split(QLatin1Char('/'));
		QString prefix;
		for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
			prefix = prefix.isEmpty() ? parts.at(i) : prefix + QLatin1Char('/') + parts.at(i);
			if (filePaths.contains(prefix)) {
				error = QStringLiteral("ZIP 中文件与目录路径发生冲突");
				return false;
			}
		}
	}
	const QStringList requiredFiles = {
		QStringLiteral("Mumble_Hoshi.exe"),
		QStringLiteral("HoshiUpdater.exe"),
		QStringLiteral("msvcp140.dll"),
		QStringLiteral("msvcp140_1.dll"),
		QStringLiteral("vcruntime140.dll"),
		QStringLiteral("vcruntime140_1.dll"),
		QStringLiteral("speexdsp.dll"),
		QStringLiteral("rnnoise.dll"),
	};
	for (const QString &required : requiredFiles) {
		if (!filePaths.contains(required.toLower())) {
			error = QStringLiteral("ZIP 缺少关键程序或运行库依赖");
			return false;
		}
	}

	return true;
}

bool checkExistingChainNoReparse(const QString &installRoot, const QString &rel, QString &error) {
	const DWORD rootAttr = fileAttributes(installRoot);
	if (rootAttr == INVALID_FILE_ATTRIBUTES || !(rootAttr & FILE_ATTRIBUTE_DIRECTORY)
		|| (rootAttr & FILE_ATTRIBUTE_REPARSE_POINT)) {
		error = QStringLiteral("便携安装根目录不存在、不是目录或为重解析点");
		return false;
	}

	const QStringList segments = rel.split(QLatin1Char('/'));
	QString current = installRoot;
	for (qsizetype i = 0; i < segments.size(); ++i) {
		current = QDir(current).filePath(segments.at(i));
		const DWORD attr = fileAttributes(current);
		if (attr == INVALID_FILE_ATTRIBUTES) {
			continue;
		}
		if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
			error = QStringLiteral("目标路径包含符号链接或重解析点");
			return false;
		}
		const bool isLast = (i + 1 == segments.size());
		if (!isLast && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
			error = QStringLiteral("目标父路径被普通文件占用");
			return false;
		}
		if (isLast && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
			error = QStringLiteral("目标文件路径被同名目录占用");
			return false;
		}
	}
	return true;
}

bool ensureParentDirectories(const QString &installRoot, const QString &rel, QStringList &createdDirs,
							 QString &error) {
	const QStringList segments = rel.split(QLatin1Char('/'));
	QString current = installRoot;
	QString currentRel;
	for (qsizetype i = 0; i + 1 < segments.size(); ++i) {
		currentRel = currentRel.isEmpty() ? segments.at(i) : currentRel + QLatin1Char('/') + segments.at(i);
		current = QDir(current).filePath(segments.at(i));
		const DWORD attr = fileAttributes(current);
		if (attr == INVALID_FILE_ATTRIBUTES) {
			const std::wstring wide = nativePath(current);
			if (CreateDirectoryW(wide.c_str(), nullptr)) {
				createdDirs.append(currentRel);
			} else {
				const DWORD code = GetLastError();
				if (code != ERROR_ALREADY_EXISTS) {
					error = winErrorText(QStringLiteral("创建目标子目录失败"), code);
					return false;
				}
			}
		}
		const DWORD after = fileAttributes(current);
		if (after == INVALID_FILE_ATTRIBUTES || !(after & FILE_ATTRIBUTE_DIRECTORY)
			|| (after & FILE_ATTRIBUTE_REPARSE_POINT)) {
			error = QStringLiteral("目标子目录无效或为重解析点");
			return false;
		}
	}
	return true;
}

void clearReadOnlyForOverwrite(const QString &path, DWORD attributes) {
	if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
		const std::wstring wide = nativePath(path);
		SetFileAttributesW(wide.c_str(), attributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
	}
}

bool writeCleanupMarker(const QString &selfDir, QString &error) {
	const QString path = QDir(selfDir).filePath(QStringLiteral("cleanup.ok"));
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		error = QStringLiteral("无法写入清理标记文件");
		return false;
	}
	const QByteArray content = QByteArrayLiteral("ok\n");
	const qint64 written = file.write(content);
	file.close();
	if (written != content.size() || file.error() != QFileDevice::NoError) {
		error = QStringLiteral("写入清理标记文件不完整");
		return false;
	}
	return true;
}

void showFailureDialog(const QString &message) {
#ifdef HOSHI_UPDATER_TEST
	Q_UNUSED(message);
#else
	const QString caption = QStringLiteral("Mumble_Hoshi 更新失败");
	MessageBoxW(nullptr, reinterpret_cast<LPCWSTR>(message.utf16()),
				reinterpret_cast<LPCWSTR>(caption.utf16()), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#endif
}

class UpdaterRunner {
public:
	UpdaterRunner(const QString &selfDir, const QString &installRoot, const UpdateLogger &logger)
		: m_selfDir(selfDir), m_installRoot(installRoot), m_log(logger) {}

	int run(const QString &parentPidText) {
		QString error;
		if (!isValidTempDirName(QDir(m_selfDir).dirName())) {
			return fail(QStringLiteral("更新器所在临时目录名称不符合 .hoshi-update-XXXXXX 规则"));
		}
		if (isReparseOrSymlink(m_selfDir) || isReparseOrSymlink(m_installRoot)) {
			return fail(QStringLiteral("临时目录或便携安装根目录为符号链接/重解析点"));
		}

		const QString selfParent = QDir::cleanPath(QFileInfo(m_selfDir).absoluteDir().absolutePath());
		if (selfParent.compare(m_installRoot, Qt::CaseInsensitive) != 0) {
			return fail(QStringLiteral("安装目录参数与更新器所在目录的父目录不一致"));
		}

		for (const QString &marker : { QStringLiteral("Mumble_Hoshi.exe"), QStringLiteral("portable.ini") }) {
			const QString markerPath = QDir(m_installRoot).filePath(marker);
			const QFileInfo markerInfo(markerPath);
			if (!markerInfo.exists() || !markerInfo.isFile() || isReparseOrSymlink(markerPath)) {
				return fail(QStringLiteral("便携根目录缺少有效的 Mumble_Hoshi.exe 或 portable.ini"));
			}
		}

		const QByteArray rootHash = QCryptographicHash::hash(
			m_installRoot.toLower().toUtf8(), QCryptographicHash::Sha256).toHex();
		const QString lockPath = QDir::temp().absoluteFilePath(
			QStringLiteral(".hoshi-updater-") + QString::fromLatin1(rootHash.left(32)) + QStringLiteral(".lock"));
		m_lock = std::make_unique<QLockFile>(lockPath);
		if (!m_lock->tryLock(1000)) {
			return fail(QStringLiteral("另一个更新程序正在运行或更新锁被占用"));
		}

		DWORD pid = 0;
		if (!parsePid(parentPidText, GetCurrentProcessId(), pid, error)) {
			return fail(error);
		}
		m_log.write(QStringLiteral("开始校验更新输入"));
		if (!waitForParentExit(pid, error)) {
			return fail(error);
		}
		m_log.write(QStringLiteral("原客户端已退出，锁已获取"));

		QByteArray jsonBytes;
		QByteArray signature;
		if (!readFileBounded(QDir(m_selfDir).filePath(QStringLiteral("version.json")), 1, kMaxManifestSize,
							 jsonBytes, error)
			|| !readFileBounded(QDir(m_selfDir).filePath(QStringLiteral("version.json.sig")), 64, 64, signature,
								error)) {
			return fail(error);
		}

		hoshi::UpdateManifest manifest;
		if (!hoshi::verifyManifest(jsonBytes, signature, manifest, error)) {
			return fail(QStringLiteral("版本清单验签或格式校验失败：%1").arg(error));
		}
		if (!hoshi::isNewerVersion(manifest.version, hoshi::hoshiClientVersion())) {
			return fail(QStringLiteral("清单版本不高于当前客户端内置版本"));
		}
		if (!isLowerHexSha256(manifest.sha256)) {
			return fail(QStringLiteral("清单 SHA-256 格式无效"));
		}
		m_log.write(QStringLiteral("清单签名与版本检查通过: v%1").arg(manifest.version));

		QByteArray archiveBytes;
		if (!readFileBounded(QDir(m_selfDir).filePath(QStringLiteral("update.zip")), 1, kMaxArchiveSize,
							 archiveBytes, error)) {
			return fail(error);
		}
		if (archiveBytes.size() != manifest.size) {
			return fail(QStringLiteral("归档大小与清单不一致"));
		}
		if (QCryptographicHash::hash(archiveBytes, QCryptographicHash::Sha256).toHex() != manifest.sha256) {
			return fail(QStringLiteral("归档 SHA-256 与清单不一致"));
		}
		m_ownedUpdate = true;
		m_log.write(QStringLiteral("归档大小与 SHA-256 校验通过"));

		{
			QBuffer buffer(&archiveBytes);
			if (!buffer.open(QIODevice::ReadOnly)) {
				return fail(QStringLiteral("无法打开内存归档缓冲区"));
			}
			QZipReader reader(&buffer);
			QList<ArchiveEntry> entries;
			if (!inspectArchive(reader, entries, error)) {
				buffer.close();
				return fail(error);
			}

			{
				QTemporaryDir stageDir(QDir(m_selfDir).filePath(QStringLiteral("stage-XXXXXX")));
				if (!stageDir.isValid()) {
					buffer.close();
					return fail(QStringLiteral("无法创建解压暂存目录"));
				}
				stageDir.setAutoRemove(false);
				m_stageDir = QDir::cleanPath(stageDir.path());
			}
			if (!extractFiles(reader, entries, error)) {
				reader.close();
				buffer.close();
				return fail(error);
			}
			if (reader.status() != QZipReader::NoError) {
				reader.close();
				buffer.close();
				return fail(QStringLiteral("解压过程中 ZIP 读取器报告错误"));
			}
			reader.close();
			buffer.close();
			m_entries = std::move(entries);
		}
		m_log.write(QStringLiteral("归档已完整解压至暂存目录并通过条目白名单校验"));

		QTemporaryDir backupDir(QDir(m_selfDir).filePath(QStringLiteral("backup-XXXXXX")));
		if (!backupDir.isValid()) {
			return fail(QStringLiteral("无法创建原文件备份目录"));
		}
		backupDir.setAutoRemove(false);
		m_backupDir = QDir::cleanPath(backupDir.path());

		QStringList plan;
		for (const ArchiveEntry &entry : std::as_const(m_entries)) {
			if (entry.isDir || entry.relativePath == QStringLiteral("portable.ini")) {
				continue;
			}
			if (!checkExistingChainNoReparse(m_installRoot, entry.relativePath, error)) {
				return fail(error);
			}
			const QString destPath = QDir(m_installRoot).filePath(entry.relativePath);
			const DWORD destAttr = fileAttributes(destPath);
			if (entry.relativePath.startsWith(QStringLiteral("SoundPacks/")) && destAttr != INVALID_FILE_ATTRIBUTES) {
				continue;
			}
			plan.append(entry.relativePath);
		}
		std::sort(plan.begin(), plan.end());

		for (const QString &rel : std::as_const(plan)) {
			if (!installOneFile(rel, error)) {
				error = rel + QStringLiteral(": ") + error;
				return fail(error);
			}
		}
		m_log.write(QStringLiteral("文件替换完成，保留 portable.ini、已有 SoundPacks 和全部未列入文件"));

#ifndef HOSHI_UPDATER_TEST
		qint64 childPid = 0;
		const QString clientPath = QDir(m_installRoot).filePath(QStringLiteral("Mumble_Hoshi.exe"));
		if (!QProcess::startDetached(clientPath, QStringList(), m_installRoot, &childPid)) {
			return fail(QStringLiteral("新版主程序 Mumble_Hoshi.exe 自动启动失败"));
		}
		m_log.write(QStringLiteral("已启动新版客户端，PID=%1").arg(childPid));
#else
		m_log.write(QStringLiteral("测试宏已启用：跳过客户端重启"));
#endif

		if (!m_stageDir.isEmpty()) {
			QDir(m_stageDir).removeRecursively();
		}
		if (!m_backupDir.isEmpty()) {
			QDir(m_backupDir).removeRecursively();
		}
		QFile::remove(QDir(m_selfDir).filePath(QStringLiteral("update.zip")));
		m_log.write(QStringLiteral("更新成功，已清理 ZIP 与暂存目录"));

		QString markerError;
		if (!writeCleanupMarker(m_selfDir, markerError)) {
			m_log.write(markerError);
		}
		return 0;
	}

private:
	bool extractFiles(QZipReader &reader, const QList<ArchiveEntry> &entries, QString &error) {
		for (const ArchiveEntry &entry : entries) {
			if (entry.isDir) {
				continue;
			}
			const QByteArray data = reader.fileData(entry.originalName);
			if (reader.status() != QZipReader::NoError || data.size() != entry.size) {
				error = QStringLiteral("读取或解压 ZIP 条目失败");
				return false;
			}
			const QString outPath = QDir::cleanPath(QDir(m_stageDir).filePath(entry.relativePath));
			const QString stagePrefix = QDir::cleanPath(m_stageDir) + QLatin1Char('/');
			if (!outPath.startsWith(stagePrefix)) {
				error = QStringLiteral("暂存路径越界");
				return false;
			}
			if (!QDir().mkpath(QFileInfo(outPath).path())) {
				error = QStringLiteral("创建暂存子目录失败");
				return false;
			}
			QFile outFile(outPath);
			if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				error = QStringLiteral("写入暂存文件失败");
				return false;
			}
			const qint64 written = outFile.write(data);
			outFile.close();
			if (written != data.size() || outFile.error() != QFileDevice::NoError) {
				error = QStringLiteral("暂存文件写入不完整");
				return false;
			}
		}
		return true;
	}

	bool installOneFile(const QString &rel, QString &error) {
		const QString destPath = QDir(m_installRoot).filePath(rel);
		const QString stagedPath = QDir(m_stageDir).filePath(rel);
		const QString backupPath = QDir(m_backupDir).filePath(rel);

		DWORD destAttr = fileAttributes(destPath);
		if (destAttr != INVALID_FILE_ATTRIBUTES
			&& (destAttr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
			error = QStringLiteral("目标文件为目录、符号链接或重解析点");
			return false;
		}

		if (!ensureParentDirectories(m_installRoot, rel, m_createdDirs, error)) {
			return false;
		}

		const bool hadOriginal = destAttr != INVALID_FILE_ATTRIBUTES;
		if (hadOriginal) {
			if (!QDir().mkpath(QFileInfo(backupPath).path())) {
				error = QStringLiteral("创建备份子目录失败");
				return false;
			}
			if (fileAttributes(backupPath) != INVALID_FILE_ATTRIBUTES || !QFile::copy(destPath, backupPath)) {
				error = QStringLiteral("备份原文件失败");
				return false;
			}
		}

		InstallRecord record;
		record.relativePath = rel;
		record.hadOriginal = hadOriginal;
		record.backupPath = backupPath;

		const std::wstring stagedWide = nativePath(stagedPath);
		const std::wstring destWide = nativePath(destPath);
		const DWORD moveFlags = MOVEFILE_WRITE_THROUGH | (hadOriginal ? MOVEFILE_REPLACE_EXISTING : 0);
		if (!MoveFileExW(stagedWide.c_str(), destWide.c_str(), moveFlags)) {
			error = winErrorText(QStringLiteral("替换目标文件失败"), GetLastError());
			return false;
		}
		m_records.append(record);
		return true;
	}

	bool rollbackChanges() {
		bool ok = true;
		for (qsizetype i = m_records.size(); i > 0; --i) {
			const InstallRecord &record = m_records.at(i - 1);
			const QString destPath = QDir(m_installRoot).filePath(record.relativePath);
			const std::wstring destWide = nativePath(destPath);
			if (record.hadOriginal) {
				const std::wstring backupWide = nativePath(record.backupPath);
				BOOL moved = MoveFileExW(backupWide.c_str(), destWide.c_str(),
										 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
				if (!moved) {
					clearReadOnlyForOverwrite(destPath, fileAttributes(destPath));
					moved = MoveFileExW(backupWide.c_str(), destWide.c_str(),
										MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
				}
				if (!moved) {
					ok = false;
					m_log.write(winErrorText(QStringLiteral("回滚恢复文件失败: ") + record.relativePath, GetLastError()));
				}
			} else {
				const DWORD attr = fileAttributes(destPath);
				if (attr != INVALID_FILE_ATTRIBUTES) {
					BOOL deleted = false;
					if (!(attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
						clearReadOnlyForOverwrite(destPath, attr);
						deleted = DeleteFileW(destWide.c_str());
					}
					if (!deleted) {
						ok = false;
						m_log.write(QStringLiteral("回滚删除新增文件失败: ") + record.relativePath);
					}
				}
			}
		}
		m_records.clear();

		for (qsizetype i = m_createdDirs.size(); i > 0; --i) {
			const QString dirPath = QDir(m_installRoot).filePath(m_createdDirs.at(i - 1));
			if (fileAttributes(dirPath) != INVALID_FILE_ATTRIBUTES) {
				const std::wstring wide = nativePath(dirPath);
				RemoveDirectoryW(wide.c_str());
			}
		}
		m_createdDirs.clear();
		return ok;
	}

	int fail(const QString &reason) {
		m_log.write(QStringLiteral("失败: ") + reason);
		const bool touched = !m_records.isEmpty() || !m_createdDirs.isEmpty();
		const bool rollbackOk = touched ? rollbackChanges() : true;

		if (!m_stageDir.isEmpty() && m_ownedUpdate) {
			QDir(m_stageDir).removeRecursively();
		}
		if (m_ownedUpdate && (!touched || rollbackOk)) {
			if (!m_backupDir.isEmpty()) {
				QDir(m_backupDir).removeRecursively();
			}
		}
		if (m_ownedUpdate) {
			QFile::remove(QDir(m_selfDir).filePath(QStringLiteral("update.zip")));
		}

		if (!touched) {
			m_log.write(QStringLiteral("更新在修改安装文件前终止"));
			showFailureDialog(QStringLiteral("更新失败，便携安装文件未被修改。\n\n原因：%1\n\n详细日志：%2")
								  .arg(reason, m_log.path()));
			return 1;
		}
		if (rollbackOk) {
			m_log.write(QStringLiteral("失败更新已成功回滚"));
			showFailureDialog(QStringLiteral("更新失败，已回滚恢复原文件。\n\n原因：%1\n\n详细日志：%2")
								  .arg(reason, m_log.path()));
			if (m_ownedUpdate) {
				QString markerError;
				if (!writeCleanupMarker(m_selfDir, markerError)) {
					m_log.write(markerError);
				}
			}
			return 1;
		}

		m_log.write(QStringLiteral("自动回滚未完全成功，保留备份目录: ") + m_backupDir);
		showFailureDialog(QStringLiteral("更新失败且自动回滚未完全成功，请勿立即启动客户端。\n\n原因：%1\n\n原文件备份目录：\n%2\n\n详细日志：%3")
							  .arg(reason, m_backupDir, m_log.path()));
		return 2;
	}

	QString m_selfDir;
	QString m_installRoot;
	const UpdateLogger &m_log;
	bool m_ownedUpdate = false;
	std::unique_ptr<QLockFile> m_lock;
	QString m_stageDir;
	QString m_backupDir;
	QList<ArchiveEntry> m_entries;
	QList<InstallRecord> m_records;
	QStringList m_createdDirs;
};

} // namespace

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	(void) app;
	QCoreApplication::setApplicationName(QStringLiteral("HoshiUpdater"));
	QCoreApplication::setOrganizationName(QStringLiteral("Hoshi"));

	const QString selfDir = QDir::cleanPath(QFileInfo(QCoreApplication::applicationFilePath()).absolutePath());
	const QString installRoot = [&]() {
		const QStringList args = QCoreApplication::arguments();
		if (args.size() != 3) {
			return QString();
		}
		const QString raw = QDir::cleanPath(args.at(2));
		return QDir::isAbsolutePath(args.at(2)) ? QDir(raw).absolutePath() : QString();
	}();
	const QString canonicalRoot = installRoot.isEmpty() ? QString() : QDir::cleanPath(installRoot);

	UpdateLogger logger;
	if (isValidTempDirName(QDir(selfDir).dirName())) {
		logger.setPath(QDir(selfDir).filePath(QStringLiteral("updater.log")));
	}

	const QStringList args = QCoreApplication::arguments();
	if (args.size() != 3 || canonicalRoot.isEmpty()) {
		logger.write(QStringLiteral("失败: 命令行参数数量或安装目录路径无效"));
		showFailureDialog(QStringLiteral("更新器启动参数无效。\n\n详细日志：%1").arg(logger.path()));
		return 1;
	}

	UpdaterRunner runner(selfDir, canonicalRoot, logger);
	return runner.run(args.at(1));
}
