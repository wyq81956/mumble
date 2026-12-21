// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "Screen.h"

#include "MumbleApplication.h"

#include <QScreen>
#include <QWidget>
#include <QWindow>

namespace Mumble {
namespace Screen {

	QWindow *windowFromWidget(const QWidget &widget) {
		QWindow *window = widget.windowHandle();
		if (window) {
			return window;
		}

		const QWidget *parent = widget.nativeParentWidget();
		if (parent) {
			return parent->windowHandle();
		}

		return nullptr;
	}

	QScreen *screenFromWidget(const QWidget &widget) {
		const QWindow *window = windowFromWidget(widget);
		if (window && window->screen()) {
			return window->screen();
		}

		return qApp->primaryScreen();
	}

	QScreen *screenAt(const QPoint &point) { return qApp->screenAt(point); }

	void centerOnScreen(QWidget &widget) {
		const QScreen *screen = screenFromWidget(widget);
		if (!screen) {
			return;
		}
#ifdef Q_OS_WIN
		// Include the native title bar and frame before the first show.
		widget.winId();
#endif
		const QRect available = screen->availableGeometry();
		QRect frame           = widget.frameGeometry();
		frame.moveCenter(available.center());
		widget.move(qMax(available.left(), frame.left()), qMax(available.top(), frame.top()));
	}

} // namespace Screen
} // namespace Mumble
