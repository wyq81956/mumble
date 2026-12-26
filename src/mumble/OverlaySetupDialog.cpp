// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "OverlaySetupDialog.h"

#include "OverlayPositionPreset.h"
#include "Screen.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QLineF>
#include <QtCore/QVector>
#include <QtGui/QColor>
#include <QtGui/QFontMetrics>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPalette>
#include <QtGui/QPen>
#include <QtGui/QRadialGradient>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QVBoxLayout>

namespace {

class OverlayPreviewWidget : public QWidget {
public:
	explicit OverlayPreviewWidget(QWidget *parent = nullptr)
		: QWidget(parent), m_enabled(true), m_mode(OverlaySettings::Talking), m_memberCount(1), m_fX(1.0f), m_fY(0.4f),
		  m_anchorBottom(false) {
		setObjectName(QStringLiteral("overlaySetupPreview"));
		setProperty("memberCount", m_memberCount);
	}

	QSize sizeHint() const override {
		return QSize(430, 196);
	}

	QSize minimumSizeHint() const override {
		return QSize(300, 140);
	}

	void setState(bool enabled, OverlaySettings::OverlayShow mode, float fX, float fY, bool anchorBottom) {
		m_enabled     = enabled;
		m_mode        = mode;
		m_memberCount = !m_enabled ? 0 : (m_mode == OverlaySettings::HomeChannel ? 3 : 1);
		m_fX          = fX;
		m_fY          = fY;
		m_anchorBottom = anchorBottom;
		setProperty("memberCount", m_memberCount);
		update();
	}

	int memberCount() const {
		return m_memberCount;
	}

protected:
	void paintEvent(QPaintEvent *) override;

private:
	bool m_enabled;
	OverlaySettings::OverlayShow m_mode;
	int m_memberCount;
	float m_fX;
	float m_fY;
	bool m_anchorBottom;
};

static qreal ridgeYAt(const QVector< QPointF > &ridge, qreal xFraction, qreal height) {
	for (int i = 0; i + 1 < ridge.size(); ++i) {
		if (xFraction >= ridge[i].x() && xFraction <= ridge[i + 1].x()) {
			const qreal span = ridge[i + 1].x() - ridge[i].x();
			const qreal t    = span > 0.0 ? (xFraction - ridge[i].x()) / span : 0.0;
			return (ridge[i].y() + t * (ridge[i + 1].y() - ridge[i].y())) * height;
		}
	}
	return ridge.last().y() * height;
}

static void drawMountainLayer(QPainter &painter, qreal width, qreal height, const QVector< QPointF > &ridge,
							  const QColor &topColor, const QColor &bottomColor, const QColor &ridgeColor) {
	QPainterPath path;
	path.moveTo(0.0, height);
	qreal topY = height;
	for (const QPointF &point : ridge) {
		const qreal y = point.y() * height;
		path.lineTo(point.x() * width, y);
		topY = qMin(topY, y);
	}
	path.lineTo(width, height);
	path.closeSubpath();

	QLinearGradient gradient(0.0, topY, 0.0, height);
	gradient.setColorAt(0.0, topColor);
	gradient.setColorAt(1.0, bottomColor);
	painter.fillPath(path, gradient);

	QPainterPath ridgePath;
	ridgePath.moveTo(ridge.first().x() * width, ridge.first().y() * height);
	for (int i = 1; i < ridge.size(); ++i) {
		ridgePath.lineTo(ridge[i].x() * width, ridge[i].y() * height);
	}
	painter.setPen(QPen(ridgeColor, qMax(1.0, width / 430.0)));
	painter.setBrush(Qt::NoBrush);
	painter.drawPath(ridgePath);
}

static void drawPine(QPainter &painter, qreal baseX, qreal baseY, qreal treeHeight, const QColor &color) {
	painter.setPen(Qt::NoPen);
	painter.setBrush(color);
	painter.drawRect(
		QRectF(baseX - treeHeight * 0.035, baseY - treeHeight * 0.12, treeHeight * 0.07, treeHeight * 0.12));
	for (int tier = 0; tier < 3; ++tier) {
		const qreal top    = baseY - treeHeight * (0.32 + tier * 0.25);
		const qreal bottom = baseY - treeHeight * (0.02 + tier * 0.25);
		const qreal halfW  = treeHeight * (0.28 - tier * 0.06);
		QPainterPath triangle;
		triangle.moveTo(baseX, top);
		triangle.lineTo(baseX - halfW, bottom);
		triangle.lineTo(baseX + halfW, bottom);
		triangle.closeSubpath();
		painter.drawPath(triangle);
	}
}

static void drawMicrophone(QPainter &painter, const QPointF &center, qreal size, const QColor &color) {
	painter.save();
	painter.setPen(Qt::NoPen);
	painter.setBrush(color);
	painter.drawRoundedRect(QRectF(center.x() - size * 0.16, center.y() - size * 0.42, size * 0.32, size * 0.56),
							size * 0.16, size * 0.16);
	painter.setBrush(Qt::NoBrush);
	painter.setPen(QPen(color, qMax(1.0, size * 0.11), Qt::SolidLine, Qt::RoundCap));
	painter.drawArc(QRectF(center.x() - size * 0.28, center.y() - size * 0.22, size * 0.56, size * 0.56), 180 * 16,
					180 * 16);
	painter.drawLine(QPointF(center.x(), center.y() + size * 0.34), QPointF(center.x(), center.y() + size * 0.47));
	painter.drawLine(QPointF(center.x() - size * 0.19, center.y() + size * 0.47),
					 QPointF(center.x() + size * 0.19, center.y() + size * 0.47));
	painter.restore();
}

static void drawSoundWaves(QPainter &painter, const QPointF &origin, qreal size, const QColor &color) {
	painter.save();
	painter.setBrush(Qt::NoBrush);
	painter.setPen(QPen(color, qMax(1.0, size * 0.1), Qt::SolidLine, Qt::RoundCap));
	for (int i = 0; i < 2; ++i) {
		const qreal radius = size * (0.3 + i * 0.24);
		painter.drawArc(QRectF(origin.x() - radius, origin.y() - radius, radius * 2.0, radius * 2.0), -45 * 16,
						90 * 16);
	}
	painter.restore();
}

void OverlayPreviewWidget::paintEvent(QPaintEvent *) {
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing, true);
	painter.setRenderHint(QPainter::TextAntialiasing, true);

	const qreal width  = this->width();
	const qreal height = this->height();
	if (width <= 0.0 || height <= 0.0) {
		return;
	}

	const qreal scale = qMin(width / 430.0, height / 196.0);
	const QRectF bounds(0.0, 0.0, width, height);

	QLinearGradient sky(0.0, 0.0, 0.0, height);
	sky.setColorAt(0.0, QColor(8, 24, 44));
	sky.setColorAt(0.55, QColor(16, 68, 92));
	sky.setColorAt(1.0, QColor(24, 112, 124));
	painter.fillRect(bounds, sky);

	QRadialGradient horizonGlow(QPointF(width * 0.72, height * 0.58), width * 0.55);
	horizonGlow.setColorAt(0.0, QColor(64, 210, 220, 58));
	horizonGlow.setColorAt(1.0, QColor(64, 210, 220, 0));
	painter.fillRect(bounds, horizonGlow);

	const QPointF starPositions[] = { QPointF(0.06, 0.12), QPointF(0.16, 0.07), QPointF(0.28, 0.14),
									  QPointF(0.39, 0.08), QPointF(0.52, 0.13), QPointF(0.63, 0.07),
									  QPointF(0.86, 0.09), QPointF(0.93, 0.18), QPointF(0.46, 0.2) };
	painter.setPen(Qt::NoPen);
	for (int i = 0; i < 9; ++i) {
		const qreal radius = (i % 3 == 0 ? 1.3 : 0.85) * scale;
		painter.setBrush(QColor(205, 242, 255, i % 2 == 0 ? 165 : 105));
		painter.drawEllipse(QPointF(starPositions[i].x() * width, starPositions[i].y() * height), radius, radius);
	}

	const QPointF moonCenter(width * 0.80, height * 0.24);
	const qreal moonRadius = qMin(width, height) * 0.052;
	QRadialGradient moonGlow(moonCenter, moonRadius * 3.2);
	moonGlow.setColorAt(0.0, QColor(165, 242, 245, 70));
	moonGlow.setColorAt(1.0, QColor(165, 242, 245, 0));
	painter.fillRect(bounds, moonGlow);
	painter.setBrush(QColor(214, 248, 248, 225));
	painter.drawEllipse(moonCenter, moonRadius, moonRadius);

	const QVector< QPointF > farRidge = {
		QPointF(0.0, 0.52),  QPointF(0.10, 0.38), QPointF(0.18, 0.47), QPointF(0.30, 0.29), QPointF(0.40, 0.44),
		QPointF(0.50, 0.32), QPointF(0.61, 0.48), QPointF(0.72, 0.34), QPointF(0.83, 0.45), QPointF(0.92, 0.33),
		QPointF(1.0, 0.44)
	};
	drawMountainLayer(painter, width, height, farRidge, QColor(38, 108, 130), QColor(21, 62, 86),
					  QColor(126, 222, 232, 85));

	const QVector< QPointF > midRidge = {
		QPointF(0.0, 0.64),  QPointF(0.12, 0.50), QPointF(0.23, 0.62), QPointF(0.36, 0.43), QPointF(0.47, 0.60),
		QPointF(0.58, 0.49), QPointF(0.70, 0.63), QPointF(0.81, 0.47), QPointF(0.90, 0.58), QPointF(1.0, 0.52)
	};
	drawMountainLayer(painter, width, height, midRidge, QColor(23, 78, 101), QColor(13, 42, 62),
					  QColor(86, 196, 208, 65));

	const QVector< QPointF > nearRidge = {
		QPointF(0.0, 0.80),  QPointF(0.14, 0.68), QPointF(0.27, 0.79), QPointF(0.42, 0.65), QPointF(0.55, 0.76),
		QPointF(0.68, 0.70), QPointF(0.80, 0.82), QPointF(0.91, 0.73), QPointF(1.0, 0.79)
	};
	drawMountainLayer(painter, width, height, nearRidge, QColor(14, 45, 66), QColor(7, 24, 39),
					  QColor(52, 145, 162, 55));

	const qreal pineXs[]    = { 0.43, 0.46, 0.49, 0.53, 0.56, 0.89, 0.925 };
	const qreal pineSizes[] = { 15.0, 21.0, 17.0, 23.0, 15.0, 18.0, 22.0 };
	for (int i = 0; i < 7; ++i) {
		drawPine(painter, pineXs[i] * width, ridgeYAt(nearRidge, pineXs[i], height) + 2.0 * scale,
				 pineSizes[i] * scale, QColor(7, 25, 39));
	}

	QLinearGradient mist(0.0, height * 0.62, 0.0, height * 0.88);
	mist.setColorAt(0.0, QColor(80, 210, 218, 0));
	mist.setColorAt(0.5, QColor(80, 210, 218, 22));
	mist.setColorAt(1.0, QColor(80, 210, 218, 0));
	painter.fillRect(bounds, mist);

	QRadialGradient vignette(QPointF(width * 0.5, height * 0.5), qMax(width, height) * 0.68);
	vignette.setColorAt(0.55, QColor(2, 10, 20, 0));
	vignette.setColorAt(1.0, QColor(2, 10, 20, 125));
	painter.fillRect(bounds, vignette);

	const QPointF crosshair(width * 0.68, height * 0.48);
	const qreal armGap = 4.5 * scale;
	const qreal armLen = 8.0 * scale;
	painter.setPen(QPen(QColor(2, 16, 24, 160), qMax(2.0, 3.4 * scale), Qt::SolidLine, Qt::RoundCap));
	const QLineF crossLines[] = {
		QLineF(crosshair + QPointF(-armGap - armLen, 0), crosshair + QPointF(-armGap, 0)),
		QLineF(crosshair + QPointF(armGap, 0), crosshair + QPointF(armGap + armLen, 0)),
		QLineF(crosshair + QPointF(0, -armGap - armLen), crosshair + QPointF(0, -armGap)),
		QLineF(crosshair + QPointF(0, armGap), crosshair + QPointF(0, armGap + armLen))
	};
	for (const QLineF &line : crossLines) {
		painter.drawLine(line);
	}
	painter.setPen(QPen(QColor(225, 255, 250, 220), qMax(1.2, 1.6 * scale), Qt::SolidLine, Qt::RoundCap));
	for (const QLineF &line : crossLines) {
		painter.drawLine(line);
	}
	painter.setPen(Qt::NoPen);
	painter.setBrush(QColor(225, 255, 250, 230));
	painter.drawEllipse(crosshair, 1.4 * scale, 1.4 * scale);

	const qreal compassCenterX = width * 0.68;
	const qreal compassY       = height * 0.11;
	const qreal compassHalfW   = 42.0 * scale;
	painter.setPen(QPen(QColor(170, 235, 240, 110), qMax(1.0, 1.0 * scale)));
	painter.drawLine(QPointF(compassCenterX - compassHalfW, compassY),
					 QPointF(compassCenterX + compassHalfW, compassY));
	for (int i = -4; i <= 4; ++i) {
		const qreal tickH = (i == 0 ? 5.0 : 2.5) * scale;
		painter.drawLine(QPointF(compassCenterX + i * 10.0 * scale, compassY - tickH),
						 QPointF(compassCenterX + i * 10.0 * scale, compassY + tickH));
	}
	painter.setBrush(QColor(45, 212, 191, 230));
	QPainterPath diamond;
	diamond.moveTo(compassCenterX, compassY + 8.0 * scale);
	diamond.lineTo(compassCenterX - 3.5 * scale, compassY + 12.5 * scale);
	diamond.lineTo(compassCenterX, compassY + 17.0 * scale);
	diamond.lineTo(compassCenterX + 3.5 * scale, compassY + 12.5 * scale);
	diamond.closeSubpath();
	painter.setPen(Qt::NoPen);
	painter.drawPath(diamond);

	const qreal barWidth  = 68.0 * scale;
	const qreal barX      = width - barWidth - 16.0 * scale;
	const qreal barTop    = height - 27.0 * scale;
	const qreal barHeight = 4.5 * scale;
	painter.setPen(Qt::NoPen);
	painter.setBrush(QColor(4, 16, 28, 150));
	painter.drawRoundedRect(QRectF(barX - 3.0 * scale, barTop - 3.0 * scale, barWidth + 6.0 * scale, 18.0 * scale),
							4.0 * scale, 4.0 * scale);
	painter.setBrush(QColor(56, 189, 248, 215));
	painter.drawRoundedRect(QRectF(barX, barTop, barWidth * 0.86, barHeight), barHeight / 2.0, barHeight / 2.0);
	painter.setBrush(QColor(45, 212, 191, 215));
	painter.drawRoundedRect(QRectF(barX, barTop + 8.5 * scale, barWidth * 0.64, barHeight), barHeight / 2.0,
						 barHeight / 2.0);

	QFont badgeFont = font();
	badgeFont.setPixelSize(qMax(9, qRound(10.0 * scale)));
	painter.setFont(badgeFont);
	const QString badgeText = QCoreApplication::translate("OverlaySetupDialog", "Live preview");
	const QFontMetricsF badgeMetrics(badgeFont);
	const qreal dotSpace = 12.0 * scale;
	const qreal badgeW   = badgeMetrics.horizontalAdvance(badgeText) + dotSpace + 18.0 * scale;
	const qreal badgeH   = 20.0 * scale;
	const qreal badgeX = (m_fX >= 0.5) ? 10.0 * scale : (width - badgeW - 10.0 * scale);
	const QRectF badgeRect(badgeX, 8.0 * scale, badgeW, badgeH);
	painter.setBrush(QColor(5, 18, 30, 150));
	painter.setPen(QPen(QColor(120, 220, 225, 55), qMax(1.0, scale)));
	painter.drawRoundedRect(badgeRect, badgeH / 2.0, badgeH / 2.0);
	painter.setPen(Qt::NoPen);
	painter.setBrush(m_enabled ? QColor(45, 212, 191) : QColor(148, 163, 184));
	painter.drawEllipse(QPointF(badgeRect.left() + 9.0 * scale, badgeRect.center().y()), 2.6 * scale, 2.6 * scale);
	painter.setBrush(Qt::NoBrush);
	painter.setPen(QPen(QColor(212, 238, 242, 225)));
	painter.drawText(badgeRect.adjusted(15.0 * scale, 0.0, -4.0 * scale, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
					 badgeText);

	if (!m_enabled) {
		QFont statusFont = font();
		statusFont.setPixelSize(qMax(9, qRound(12.0 * scale)));
		painter.setFont(statusFont);
		const QString statusText = QCoreApplication::translate("OverlaySetupDialog", "Overlay disabled");
		const QFontMetricsF statusMetrics(statusFont);
		const qreal pillW = statusMetrics.horizontalAdvance(statusText) + 44.0 * scale;
		const qreal pillH = 32.0 * scale;
		const QRectF pillRect(14.0 * scale, (height - pillH) / 2.0, pillW, pillH);
		painter.setBrush(QColor(6, 20, 34, 175));
		painter.setPen(QPen(QColor(148, 163, 184, 70), qMax(1.0, scale)));
		painter.drawRoundedRect(pillRect, pillH / 2.0, pillH / 2.0);

		const QPointF powerCenter(pillRect.left() + 17.0 * scale, pillRect.center().y() + 0.5 * scale);
		const qreal powerRadius = 5.5 * scale;
		painter.setBrush(Qt::NoBrush);
		painter.setPen(QPen(QColor(170, 195, 210, 210), qMax(1.2, 1.5 * scale), Qt::SolidLine, Qt::RoundCap));
		painter.drawArc(QRectF(powerCenter.x() - powerRadius, powerCenter.y() - powerRadius, powerRadius * 2.0,
							  powerRadius * 2.0),
						40 * 16, 280 * 16);
		painter.drawLine(QPointF(powerCenter.x(), powerCenter.y() - powerRadius - 1.0 * scale),
						 QPointF(powerCenter.x(), powerCenter.y() - 0.5 * scale));
		painter.setPen(QPen(QColor(205, 222, 232, 225)));
		painter.drawText(pillRect.adjusted(31.0 * scale, 0.0, -8.0 * scale, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
						 statusText);
		return;
	}

	const int count       = m_memberCount;
	const qreal rowHeight = qMax(13.0, 16.0 * scale);
	const qreal rowGap    = qMax(2.5, 3.5 * scale);
	const qreal totalH    = count * rowHeight + qMax(0, count - 1) * rowGap;

	// Keep right-aligned rows horizontally clear of the crosshair so any preset height avoids it.
	const qreal crosshairHalf = armGap + armLen;
	const qreal marginX       = 12.0 * scale;
	const qreal maxRightX     = width - marginX;
	const qreal minRightListX = crosshair.x() + crosshairHalf + marginX;
	const qreal listW         = qMin(116.0 * scale, qMax(48.0 * scale, maxRightX - minRightListX));
	const qreal listXRight    = qMax(marginX, maxRightX - listW);
	const qreal listXLeft     = marginX;
	const qreal listX         = listXLeft + m_fX * qMax(0.0, listXRight - listXLeft);

	const qreal startY = OverlayPositionPreset::anchoredListBaseY(m_fY, m_anchorBottom, 0.0, totalH, height);

	const QString names[] = { QCoreApplication::translate("OverlaySetupDialog", "Luna"),
							  QCoreApplication::translate("OverlaySetupDialog", "Kai"),
							  QCoreApplication::translate("OverlaySetupDialog", "Mio") };

	for (int i = 0; i < count; ++i) {
		const bool speaker = (i == 0);
		const QRectF rowRect(listX, startY + i * (rowHeight + rowGap), listW, rowHeight);
		const qreal radius = qMin(8.0 * scale, rowHeight * 0.32);

		if (speaker) {
			painter.setPen(Qt::NoPen);
			for (int halo = 3; halo >= 1; --halo) {
				painter.setBrush(QColor(45, 212, 191, 10 * (4 - halo)));
				const qreal spread = halo * 1.2 * scale;
				painter.drawRoundedRect(rowRect.adjusted(-spread, -spread, spread, spread), radius + spread,
										radius + spread);
			}
			QLinearGradient cardGradient(rowRect.topLeft(), rowRect.bottomRight());
			cardGradient.setColorAt(0.0, QColor(16, 64, 76, 232));
			cardGradient.setColorAt(1.0, QColor(11, 34, 50, 228));
			painter.setBrush(cardGradient);
			painter.setPen(QPen(QColor(45, 212, 191, 205), qMax(1.0, 1.3 * scale)));
		} else {
			painter.setBrush(QColor(8, 20, 34, 150));
			painter.setPen(QPen(QColor(170, 210, 225, 38), qMax(1.0, scale)));
		}
		painter.drawRoundedRect(rowRect, radius, radius);

		const qreal avatarDiameter = rowHeight * 0.78;
		const QRectF avatarRect(rowRect.left() + 5.0 * scale, rowRect.center().y() - avatarDiameter / 2.0,
								avatarDiameter, avatarDiameter);
		QLinearGradient avatarGradient(avatarRect.topLeft(), avatarRect.bottomRight());
		if (speaker) {
			avatarGradient.setColorAt(0.0, QColor(45, 212, 191));
			avatarGradient.setColorAt(1.0, QColor(13, 116, 144));
		} else if (i == 1) {
			avatarGradient.setColorAt(0.0, QColor(59, 130, 246, 185));
			avatarGradient.setColorAt(1.0, QColor(30, 64, 120, 185));
		} else {
			avatarGradient.setColorAt(0.0, QColor(129, 105, 190, 180));
			avatarGradient.setColorAt(1.0, QColor(67, 52, 110, 180));
		}
		painter.setBrush(avatarGradient);
		painter.setPen(Qt::NoPen);
		painter.drawEllipse(avatarRect);

		QFont initialFont = font();
		initialFont.setPixelSize(qMax(7, qRound(avatarDiameter * 0.5)));
		initialFont.setBold(true);
		painter.setFont(initialFont);
		painter.setPen(QPen(QColor(255, 255, 255, speaker ? 245 : 190)));
		painter.drawText(avatarRect, Qt::AlignCenter, names[i].left(1));

		if (speaker) {
			painter.setBrush(QColor(52, 211, 153));
			painter.setPen(QPen(QColor(10, 34, 48), qMax(1.0, 1.4 * scale)));
			painter.drawEllipse(QPointF(avatarRect.right() - 0.8 * scale, avatarRect.bottom() - 0.8 * scale), 2.4 * scale,
								2.4 * scale);
		}

		const qreal iconAreaW = speaker ? 30.0 * scale : 18.0 * scale;
		const QRectF nameRect(avatarRect.right() + 5.0 * scale, rowRect.top(),
							  rowRect.right() - iconAreaW - avatarRect.right() - 5.0 * scale, rowHeight);
		QFont nameFont = font();
		nameFont.setPixelSize(qMax(9, qRound(11.0 * scale)));
		nameFont.setBold(speaker);
		painter.setFont(nameFont);
		painter.setPen(speaker ? QColor(255, 255, 255) : QColor(206, 222, 232, 175));
		const QString elided =
			QFontMetrics(nameFont).elidedText(names[i], Qt::ElideRight, qMax(0, qRound(nameRect.width())));
		painter.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, elided);

		const qreal micSize = 11.0 * scale;
		if (speaker) {
			const QPointF micCenter(rowRect.right() - 21.0 * scale, rowRect.center().y() + 0.5 * scale);
			drawMicrophone(painter, micCenter, micSize, QColor(94, 234, 212));
			drawSoundWaves(painter, QPointF(micCenter.x() + micSize * 0.3, micCenter.y() - micSize * 0.05), micSize,
						   QColor(94, 234, 212));
		} else {
			drawMicrophone(painter,
						   QPointF(rowRect.right() - 12.0 * scale, rowRect.center().y() + 0.5 * scale), micSize,
						   QColor(175, 198, 214, 115));
		}
	}
}

} // namespace

OverlaySetupDialog::OverlaySetupDialog(const OverlaySettings &settings, QWidget *parent)
	: QDialog(parent), m_fX(settings.fX), m_fY(settings.fY), m_anchorBottom(settings.bAnchorBottom),
	  m_positionEdited(false) {
	setObjectName(QStringLiteral("OverlaySetupDialog"));
	setWindowTitle(QCoreApplication::translate("OverlaySetupDialog", "In-game overlay setup"));
	setMinimumWidth(380);
	setWindowFlag(Qt::WindowContextHelpButtonHint, false);

	QVBoxLayout *layout = new QVBoxLayout(this);
	layout->setContentsMargins(18, 16, 18, 16);
	layout->setSpacing(10);

	const QString introText = QCoreApplication::translate(
		"OverlaySetupDialog", "See who is talking in supported games without leaving the game.");
	QLabel *intro           = new QLabel(introText, this);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	OverlayPreviewWidget *preview = new OverlayPreviewWidget(this);
	preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	preview->setMinimumSize(300, 140);
	m_preview = preview;
	layout->addWidget(m_preview, 1);

	m_enableCheckBox = new QCheckBox(QCoreApplication::translate("OverlaySetupDialog", "Enable in-game overlay"), this);
	m_enableCheckBox->setObjectName(QStringLiteral("qcbEnableOverlay"));
	m_enableCheckBox->setChecked(settings.bEnable);
	layout->addWidget(m_enableCheckBox);

	QWidget *modeWidget     = new QWidget(this);
	QVBoxLayout *modeLayout = new QVBoxLayout(modeWidget);
	modeLayout->setContentsMargins(22, 0, 0, 0);
	modeLayout->setSpacing(4);

	m_talkingRadio = new QRadioButton(
		QCoreApplication::translate("OverlaySetupDialog", "Show only talking members (recommended)"), modeWidget);
	m_talkingRadio->setObjectName(QStringLiteral("qrbTalkingOnly"));
	m_homeChannelRadio = new QRadioButton(
		QCoreApplication::translate("OverlaySetupDialog", "Always show current channel members"), modeWidget);
	m_homeChannelRadio->setObjectName(QStringLiteral("qrbHomeChannel"));

	const bool homeChannel = settings.osShow == OverlaySettings::HomeChannel;
	m_homeChannelRadio->setChecked(homeChannel);
	m_talkingRadio->setChecked(!homeChannel);
	m_talkingRadio->setEnabled(settings.bEnable);
	m_homeChannelRadio->setEnabled(settings.bEnable);

	modeLayout->addWidget(m_talkingRadio);
	modeLayout->addWidget(m_homeChannelRadio);
	layout->addWidget(modeWidget);

	m_positionPresetLabel = new QLabel(QCoreApplication::translate("OverlaySetupDialog", "User list position"), this);
	m_positionPresetLabel->setObjectName(QStringLiteral("overlaySetupPositionPresetLabel"));
	m_positionPresetCombo = new QComboBox(this);
	m_positionPresetCombo->setObjectName(QStringLiteral("overlaySetupPositionPreset"));
	OverlayPositionPreset::setupComboBox(m_positionPresetCombo);
	m_positionPresetCombo->setCurrentIndex(static_cast< int >(OverlayPositionPreset::presetFor(settings)));
	m_positionPresetCombo->setEnabled(settings.bEnable);
	m_positionPresetLabel->setEnabled(settings.bEnable);
	m_positionPresetLabel->setBuddy(m_positionPresetCombo);

	QHBoxLayout *positionLayout = new QHBoxLayout();
	positionLayout->setContentsMargins(22, 0, 0, 0);
	positionLayout->addWidget(m_positionPresetLabel);
	positionLayout->addWidget(m_positionPresetCombo);
	positionLayout->addStretch(1);
	layout->addLayout(positionLayout);

	QLabel *laterHint = new QLabel(
		QCoreApplication::translate("OverlaySetupDialog", "Change this later on the Overlay settings page."), this);
	laterHint->setWordWrap(true);
	QPalette hintPalette = laterHint->palette();
	QColor hintColor     = hintPalette.color(QPalette::WindowText);
	hintColor.setAlphaF(0.72f);
	hintPalette.setColor(QPalette::WindowText, hintColor);
	laterHint->setPalette(hintPalette);
	layout->addWidget(laterHint);

	QDialogButtonBox *buttons = new QDialogButtonBox(this);
	QPushButton *finishButton = buttons->addButton(QCoreApplication::translate("OverlaySetupDialog", "Finish setup"),
												  QDialogButtonBox::AcceptRole);
	buttons->addButton(QCoreApplication::translate("OverlaySetupDialog", "Not now"), QDialogButtonBox::RejectRole);
	finishButton->setDefault(true);
	layout->addWidget(buttons);

	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	connect(m_enableCheckBox, &QCheckBox::toggled, this, [this](bool enabled) {
		m_talkingRadio->setEnabled(enabled);
		m_homeChannelRadio->setEnabled(enabled);
		m_positionPresetCombo->setEnabled(enabled);
		m_positionPresetLabel->setEnabled(enabled);
		updatePreview();
	});
	connect(m_talkingRadio, &QRadioButton::toggled, this, [this]() { updatePreview(); });
	connect(m_homeChannelRadio, &QRadioButton::toggled, this, [this]() { updatePreview(); });
	connect(m_positionPresetCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
		if (index < 0 || index >= OverlayPositionPreset::Count) {
			return;
		}
		OverlayPositionPreset::applyPreset(static_cast< OverlayPositionPreset::Preset >(index), m_fX, m_fY, m_anchorBottom);
		m_positionEdited = true;
		updatePreview();
	});

	updatePreview();
	adjustSize();
	Mumble::Screen::centerOnScreen(*this);
}

bool OverlaySetupDialog::isOverlayEnabled() const {
	return m_enableCheckBox->isChecked();
}

OverlaySettings::OverlayShow OverlaySetupDialog::selectedShowMode() const {
	return m_homeChannelRadio->isChecked() ? OverlaySettings::HomeChannel : OverlaySettings::Talking;
}

void OverlaySetupDialog::applyTo(OverlaySettings &settings) const {
	settings.bEnable = m_enableCheckBox->isChecked();
	settings.osShow  = selectedShowMode();
	if (settings.osShow == OverlaySettings::Talking) {
		settings.bAlwaysSelf = false;
	}
	if (m_positionEdited) {
		settings.fX           = m_fX;
		settings.fY           = m_fY;
		settings.bAnchorBottom = m_anchorBottom;
	}
}

void OverlaySetupDialog::updatePreview() {
	static_cast< OverlayPreviewWidget * >(m_preview)->setState(isOverlayEnabled(), selectedShowMode(), m_fX, m_fY,
															   m_anchorBottom);
}
