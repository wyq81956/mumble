// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "AudioOutputToken.h"
#include "AudioWizard.h"
#include "MainWindow.h"
#include "Global.h"
#include "GlobalShortcut.h"
#include "GlobalShortcutButtons.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QTimer>
#include <QVBoxLayout>

void AudioWizard::runQuickSetup(QWidget *parent) {
	Settings &settings = Global::get().s;
	QDialog dialog(parent);
	dialog.setWindowTitle(tr("Quick setup"));
	dialog.setMinimumWidth(440);
	auto *layout = new QVBoxLayout(&dialog);
	layout->setSpacing(14);
	auto *intro = new QLabel(tr("Choose a nickname and test your audio. You can change these settings later."));
	intro->setWordWrap(true);
	layout->addWidget(intro);

	auto *form = new QFormLayout();
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	layout->addLayout(form);
	auto *nickname = new QLineEdit(settings.qsUsername);
	form->addRow(tr("Nickname"), nickname);

	AudioInputRegistrar *input =
		AudioInputRegistrar::qmNew ? AudioInputRegistrar::qmNew->value(AudioInputRegistrar::current) : nullptr;
	AudioOutputRegistrar *output =
		AudioOutputRegistrar::qmNew ? AudioOutputRegistrar::qmNew->value(AudioOutputRegistrar::current) : nullptr;
	auto addDevice = [&](const QString &label, auto *registrar) {
		auto *devices = new QComboBox();
		devices->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		devices->setMinimumContentsLength(20);
		form->addRow(label, devices);
		if (registrar) {
			for (const auto &device : registrar->getDeviceChoices()) {
				devices->addItem(device.first, device.second);
			}
			const int selected = devices->findData(registrar->getDeviceChoice());
			if (selected >= 0) {
				devices->setCurrentIndex(selected);
			}
		}
		if (!devices->count()) {
			devices->addItem(tr("No device available"));
		}
		devices->setEnabled(devices->count() > 1);
		return devices;
	};

	auto *mic   = addDevice(tr("Microphone"), input);
	auto *level = new QProgressBar();
	level->setRange(0, 32768);
	level->setTextVisible(false);
	form->addRow(tr("Input level"), level);
	QTimer meter;
	connect(&meter, &QTimer::timeout, &dialog, [level]() {
		const AudioInputPtr ai = Global::get().ai;
		level->setValue(ai ? static_cast< int >(ai->dMaxMic.load()) : 0);
	});
	meter.start(50);

	auto *speakers = addDevice(tr("Speakers"), output);
	auto *test     = new QPushButton(tr("Play test sound"));
	test->setAutoDefault(false);
	test->setEnabled(output && Global::get().ao);
	form->addRow(QString(), test);
	connect(test, &QPushButton::clicked, &dialog, []() {
		if (AudioOutputPtr ao = Global::get().ao) {
			ao->playSample(QLatin1String(":/wb_male.oga"), 1.0f);
		}
	});

	// Preview device changes immediately. Restore only those devices if setup is skipped.
	const QVariant oldInput  = input ? input->getDeviceChoice() : QVariant();
	const QVariant oldOutput = output ? output->getDeviceChoice() : QVariant();
	auto preview             = [&]() {
        Audio::stop();
        if (input && mic->isEnabled()) {
            input->setDeviceChoice(mic->currentData(), settings);
        }
        if (output && speakers->isEnabled()) {
            output->setDeviceChoice(speakers->currentData(), settings);
        }
        Audio::start();
        test->setEnabled(output && Global::get().ao);
	};
	connect(mic, &QComboBox::activated, &dialog, preview);
	connect(speakers, &QComboBox::activated, &dialog, preview);

	auto *voice = new QRadioButton(tr("Voice activation"));
	auto *push  = new QRadioButton(tr("Push to talk"));
	auto *bind  = new QPushButton();
	bind->setAutoDefault(false);
	form->addRow(tr("Talk mode"), voice);
	auto *pushRow = new QHBoxLayout();
	pushRow->addWidget(push);
	pushRow->addWidget(bind, 1);
	form->addRow(QString(), pushRow);
	QList< QVariant > keys;
	for (const auto &shortcut : settings.qlShortcuts) {
		if (shortcut.iIndex == Global::get().mw->gsPushTalk->idx) {
			keys = shortcut.qlButtons;
			break;
		}
	}
	voice->setChecked(settings.atTransmit != Settings::PushToTalk);
	push->setChecked(!voice->isChecked());

	auto *actions = new QDialogButtonBox();
	auto *finish  = actions->addButton(tr("Finish setup"), QDialogButtonBox::AcceptRole);
	actions->addButton(tr("Skip"), QDialogButtonBox::RejectRole);
	layout->addWidget(actions);
	finish->setDefault(true);
	auto refresh = [&]() {
		bind->setEnabled(push->isChecked());
		QStringList names;
		for (const auto &key : keys) {
			const GlobalShortcutEngine::ButtonInfo info = GlobalShortcutEngine::engine->buttonInfo(key);
			names << info.devicePrefix + info.name;
		}
		bind->setText(names.isEmpty() ? tr("Assign shortcut") : names.join(QLatin1String(" + ")));
		finish->setEnabled(!nickname->text().trimmed().isEmpty() && (!push->isChecked() || !keys.isEmpty()));
	};
	connect(bind, &QPushButton::clicked, &dialog, [&]() {
		GlobalShortcutButtons capture(&dialog);
		capture.setButtons(keys);
		if (capture.exec() == QDialog::Accepted) {
			keys = capture.buttons();
			refresh();
		}
	});
	connect(push, &QRadioButton::toggled, &dialog, refresh);
	connect(nickname, &QLineEdit::textChanged, &dialog, refresh);
	connect(actions, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	refresh();
	nickname->setFocus();
	if (dialog.exec() == QDialog::Accepted) {
		settings.qsUsername = nickname->text().simplified();
		settings.atTransmit = push->isChecked() ? Settings::PushToTalk : Settings::VAD;
		if (push->isChecked()) {
			applyPushToTalkShortcut(keys);
		}
	} else if ((input && input->getDeviceChoice() != oldInput) || (output && output->getDeviceChoice() != oldOutput)) {
		Audio::stop();
		if (input) {
			input->setDeviceChoice(oldInput, settings);
		}
		if (output) {
			output->setDeviceChoice(oldOutput, settings);
		}
		Audio::start();
	}
}
