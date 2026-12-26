// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "OverlayPositionPreset.h"

#include "Settings.h"

#include <QtCore/QCoreApplication>
#include <QtGui/QStandardItemModel>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QSizePolicy>

namespace OverlayPositionPreset {

namespace {

struct PresetCoords {
	float fX;
	float fY;
	bool anchorBottom;
};

const PresetCoords kPresetCoords[OverlayPositionPreset::Count] = {
	{ 0.0f, 0.1f, false }, { 0.0f, 0.4f, false }, { 0.0f, 0.8f, true },
	{ 1.0f, 0.1f, false }, { 1.0f, 0.4f, false }, { 1.0f, 0.8f, true },
};

constexpr float kMatchEpsilon = 0.0005f;

} // namespace

QString presetLabel(Preset preset) {
	switch (preset) {
		case TopLeft:
			return QCoreApplication::translate("OverlayPositionPreset", "Top left");
		case CenterLeft:
			return QCoreApplication::translate("OverlayPositionPreset", "Center left");
		case BottomLeft:
			return QCoreApplication::translate("OverlayPositionPreset", "Bottom left");
		case TopRight:
			return QCoreApplication::translate("OverlayPositionPreset", "Top right");
		case CenterRight:
			return QCoreApplication::translate("OverlayPositionPreset", "Center right");
		case BottomRight:
			return QCoreApplication::translate("OverlayPositionPreset", "Bottom right");
		case Custom:
		default:
			return QCoreApplication::translate("OverlayPositionPreset", "Custom");
	}
}

void setupComboBox(QComboBox *comboBox) {
	if (!comboBox) {
		return;
	}

	comboBox->clear();
	for (int i = 0; i < Count; ++i) {
		comboBox->addItem(presetLabel(static_cast< Preset >(i)));
	}
	comboBox->addItem(presetLabel(Custom));

	if (QStandardItemModel *model = qobject_cast< QStandardItemModel * >(comboBox->model())) {
		if (QStandardItem *customItem = model->item(Custom)) {
			customItem->setEnabled(false);
		}
	}

	comboBox->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	comboBox->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	comboBox->setToolTip(QCoreApplication::translate("OverlayPositionPreset", "Preset position for the user list"));
	comboBox->setCurrentIndex(CenterRight);
}

Preset presetFor(float fX, float fY, bool anchorBottom) {
	for (int i = 0; i < Count; ++i) {
		const PresetCoords &coords = kPresetCoords[i];
		if (anchorBottom == coords.anchorBottom && qAbs(fX - coords.fX) <= kMatchEpsilon
			&& qAbs(fY - coords.fY) <= kMatchEpsilon) {
			return static_cast< Preset >(i);
		}
	}
	return Custom;
}

Preset presetFor(const OverlaySettings &settings) {
	return presetFor(settings.fX, settings.fY, settings.bAnchorBottom);
}

void applyPreset(Preset preset, float &fX, float &fY, bool &anchorBottom) {
	if (preset < TopLeft || preset >= Count) {
		return;
	}

	const PresetCoords &coords = kPresetCoords[static_cast< int >(preset)];
	fX                         = coords.fX;
	fY                         = coords.fY;
	anchorBottom               = coords.anchorBottom;
}

void applyPreset(Preset preset, OverlaySettings &settings) {
	applyPreset(preset, settings.fX, settings.fY, settings.bAnchorBottom);
}

qreal anchoredListBaseY(qreal fY, bool anchorBottom, qreal boundsTop, qreal boundsBottom, qreal screenHeight) {
	const qreal anchorY     = fY * screenHeight;
	const qreal desiredBase = anchorBottom ? (anchorY - boundsBottom) : (anchorY - boundsTop);
	const qreal minBase     = -boundsTop;
	const qreal maxBase     = qMax(minBase, screenHeight - boundsBottom);
	return qBound(minBase, desiredBase, maxBase);
}

} // namespace OverlayPositionPreset
