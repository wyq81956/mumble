// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "Dota2GSI.h"
#include "Global.h"

#include <QAction>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>

QAction *createDota2Action(QWidget *parent) {
	auto *action = new QAction(QStringLiteral("Dota 2 英雄识别…"), parent);
	auto *gsi    = new Dota2GSI(parent);
	auto *dialog = new QDialog(parent);
	dialog->setWindowTitle(QStringLiteral("Dota 2 英雄识别"));
	auto *layout = new QVBoxLayout(dialog);
	auto *status = new QLabel(dialog);
	status->setTextFormat(Qt::PlainText);
	status->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(status);
	auto *help = new QLabel(QStringLiteral("首次使用请安装配置，并在 Steam 的 Dota 2 启动选项中追加\n"
										   "-gamestateintegration，然后重启游戏。\n\n"
										   "仅在本机识别英雄。关闭此窗口后继续运行，退出 Mumble 后停止。"),
							dialog);
	help->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(help);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
	auto *install = buttons->addButton(QStringLiteral("安装 GSI 配置…"), QDialogButtonBox::ActionRole);
	auto *toggle  = buttons->addButton(QString(), QDialogButtonBox::ActionRole);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
	QObject::connect(action, &QAction::triggered, dialog, [dialog]() {
		dialog->show();
		dialog->raise();
		dialog->activateWindow();
	});

	const auto refresh = [gsi, status, toggle]() {
		const bool listening = gsi->serverPort() != 0;
		toggle->setEnabled(!Global::get().s.qsDota2Token.isEmpty());
		toggle->setText(listening ? QStringLiteral("暂停识别") : QStringLiteral("开始识别"));
		if (!listening) {
			status->setText(toggle->isEnabled() ? QStringLiteral("识别已暂停") : QStringLiteral("尚未安装 GSI 配置"));
		} else if (!gsi->connected()) {
			status->setText(QStringLiteral("正在等待 Dota 2 发送数据 · 127.0.0.1:%1").arg(gsi->serverPort()));
		} else if (!gsi->heroId()) {
			status->setText(QStringLiteral("已收到游戏数据 · 未检测到本人英雄"));
		} else {
			status->setText(QStringLiteral("当前英雄：%1    ID：%2").arg(gsi->heroName().mid(14)).arg(gsi->heroId()));
		}
	};
	QObject::connect(gsi, &Dota2GSI::changed, dialog, refresh);
	const auto start = [gsi, refresh, status](const QString &token) {
		if (!gsi->start(token)) {
			status->setText(QStringLiteral("无法监听本机端口 %1：%2").arg(Dota2GSI::port).arg(gsi->error()));
			return false;
		}
		refresh();
		return true;
	};
	if (!Global::get().s.qsDota2Token.isEmpty())
		start(Global::get().s.qsDota2Token);
	else
		refresh();
	QObject::connect(toggle, &QPushButton::clicked, dialog, [gsi, start]() {
		if (gsi->serverPort())
			gsi->stop();
		else
			start(Global::get().s.qsDota2Token);
	});
	QObject::connect(install, &QPushButton::clicked, dialog, [dialog, gsi, start, refresh]() {
		QString initial;
#ifdef Q_OS_WIN
		initial = qEnvironmentVariable("ProgramFiles(x86)") + QStringLiteral("/Steam/steamapps/common/dota 2 beta");
#endif
		const QString root =
			QFileDialog::getExistingDirectory(dialog, QStringLiteral("选择 Dota 2 安装目录（dota 2 beta）"), initial);
		if (root.isEmpty())
			return;
		QDir cfg(root + QStringLiteral("/game/dota/cfg"));
		if (!cfg.exists() || !cfg.mkpath(QStringLiteral("gamestate_integration"))) {
			QMessageBox::warning(dialog, dialog->windowTitle(),
								 QStringLiteral("无法访问 game/dota/cfg，请检查游戏目录和写入权限。"));
			return;
		}
		QString token = Global::get().s.qsDota2Token;
		if (token.isEmpty())
			token = QUuid::createUuid().toString(QUuid::WithoutBraces);
		const bool running = gsi->serverPort() != 0;
		if (!start(token))
			return;
		QFile file(cfg.filePath(QStringLiteral("gamestate_integration/gamestate_integration_mumble_hoshi.cfg")));
		const QByteArray data = gsi->configuration();
		bool ok               = false;
		if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
			ok = file.write(data) == data.size() && file.flush();
			file.close();
			if (!ok)
				file.remove();
		} else if (file.open(QIODevice::ReadOnly)) {
			ok = file.read(data.size() + 1) == data;
		}
		if (!ok) {
			if (!running)
				gsi->stop();
			QMessageBox::warning(
				dialog, dialog->windowTitle(),
				QStringLiteral("无法写入配置或已有不同配置。未覆盖已有文件，请检查：\n%1").arg(file.fileName()));
			return;
		}
		Global::get().s.qsDota2Token = token;
		refresh();
		QMessageBox::information(
			dialog, dialog->windowTitle(),
			QStringLiteral("配置已就绪。请确认 Steam 启动选项包含 -gamestateintegration，然后重启 Dota 2。"));
	});
	return action;
}
