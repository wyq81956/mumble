// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_OVERLAYSETUPDIALOG_H_
#define MUMBLE_MUMBLE_OVERLAYSETUPDIALOG_H_

#include "OverlayPositionPreset.h"
#include "Settings.h"

#include <QtWidgets/QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QRadioButton;
class QWidget;

class OverlaySetupDialog : public QDialog {
	Q_DISABLE_COPY(OverlaySetupDialog)

public:
	explicit OverlaySetupDialog(const OverlaySettings &settings, QWidget *parent = nullptr);

	bool isOverlayEnabled() const;
	OverlaySettings::OverlayShow selectedShowMode() const;
	void applyTo(OverlaySettings &settings) const;

private:
	QCheckBox *m_enableCheckBox;
	QRadioButton *m_talkingRadio;
	QRadioButton *m_homeChannelRadio;
	QComboBox *m_positionPresetCombo;
	QLabel *m_positionPresetLabel;
	QWidget *m_preview;
	float m_fX;
	float m_fY;
	bool m_anchorBottom;
	bool m_positionEdited;

	void updatePreview();
};

#endif // MUMBLE_MUMBLE_OVERLAYSETUPDIALOG_H_
