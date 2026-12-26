// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_OVERLAYPOSITIONPRESET_H_
#define MUMBLE_MUMBLE_OVERLAYPOSITIONPRESET_H_

#include <QtCore/QString>
#include <QtCore/QtGlobal>

class QComboBox;
struct OverlaySettings;

namespace OverlayPositionPreset {

enum Preset {
	TopLeft = 0,
	CenterLeft,
	BottomLeft,
	TopRight,
	CenterRight,
	BottomRight,
	Count,
	Custom = Count
};

QString presetLabel(Preset preset);
void setupComboBox(QComboBox *comboBox);

Preset presetFor(float fX, float fY, bool anchorBottom);
Preset presetFor(const OverlaySettings &settings);

void applyPreset(Preset preset, float &fX, float &fY, bool &anchorBottom);
void applyPreset(Preset preset, OverlaySettings &settings);

// Returns the group's Y origin for bounds [boundsTop, boundsBottom] in group coordinates, so that the visual top
// (or bottom edge when anchorBottom is set) sits at fY * screenHeight while staying within [0, screenHeight].
qreal anchoredListBaseY(qreal fY, bool anchorBottom, qreal boundsTop, qreal boundsBottom, qreal screenHeight);

} // namespace OverlayPositionPreset

#endif // MUMBLE_MUMBLE_OVERLAYPOSITIONPRESET_H_
