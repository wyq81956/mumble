// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#include "DisplayNicknameDialog.h"

#include "DisplayNickname.h"
#include "Screen.h"

#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

DisplayNicknameDialog::DisplayNicknameDialog(Mode mode, const QString &username, const QString &nickname,
											 QWidget *parent)
	: QDialog(parent), m_mode(mode) {
	setWindowTitle(m_mode == InitialIdentity ? tr("Set username and nickname") : tr("Change nickname"));
	setMinimumWidth(440);

	auto *layout = new QVBoxLayout(this);
	auto *intro  = new QLabel(m_mode == InitialIdentity
								  ? tr("Choose a username and an optional public nickname. The nickname becomes public "
									   "after registration and can be left empty. Your username is fixed after registration.")
								  : tr("Change your public display nickname on this server. Your username cannot be changed."),
							  this);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	auto *form = new QFormLayout();
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	layout->addLayout(form);

	m_usernameEdit = new QLineEdit(username, this);
	m_usernameEdit->setObjectName(QStringLiteral("qleUsername"));
	m_usernameEdit->setReadOnly(m_mode == EditServerNickname);
	form->addRow(tr("Username"), m_usernameEdit);

	m_nicknameEdit = new QLineEdit(nickname, this);
	m_nicknameEdit->setObjectName(QStringLiteral("qleDisplayNickname"));
	m_nicknameEdit->setPlaceholderText(tr("Same as username if left empty"));
	form->addRow(tr("Nickname"), m_nicknameEdit);

	auto *hint = new QLabel(tr("If left empty, your username is shown. Your local remarks for other users are separate and "
							   "unaffected."),
						   this);
	hint->setWordWrap(true);
	layout->addWidget(hint);

	m_errorLabel = new QLabel(this);
	m_errorLabel->setWordWrap(true);
	m_errorLabel->setStyleSheet(QStringLiteral("color: #c0392b;"));
	m_errorLabel->hide();
	layout->addWidget(m_errorLabel);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	m_okButton    = buttons->button(QDialogButtonBox::Ok);
	layout->addWidget(buttons);

	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	connect(m_usernameEdit, &QLineEdit::textChanged, this, &DisplayNicknameDialog::updateValidation);
	connect(m_nicknameEdit, &QLineEdit::textChanged, this, &DisplayNicknameDialog::updateValidation);

	updateValidation();
	adjustSize();
	Mumble::Screen::centerOnScreen(*this);
	if (m_mode == InitialIdentity) {
		m_usernameEdit->setFocus();
	} else {
		m_nicknameEdit->setFocus();
		m_nicknameEdit->selectAll();
	}
}

QString DisplayNicknameDialog::username() const {
	return m_usernameEdit->text().simplified();
}

QString DisplayNicknameDialog::nickname() const {
	QString normalized;
	if (!Mumble::DisplayNickname::normalize(m_nicknameEdit->text(), normalized)) {
		return {};
	}
	return normalized;
}

void DisplayNicknameDialog::updateValidation() {
	QString normalized;
	const bool nicknameValid = Mumble::DisplayNickname::normalize(m_nicknameEdit->text(), normalized);
	const bool usernameValid = (m_mode == EditServerNickname) || !m_usernameEdit->text().simplified().isEmpty();

	if (!nicknameValid && !m_nicknameEdit->text().isEmpty()) {
		m_errorLabel->setText(tr("Nickname must be at most 32 characters and must not contain control characters, line "
								 "breaks, or bidirectional formatting characters."));
		m_errorLabel->show();
	} else {
		m_errorLabel->hide();
	}

	m_okButton->setEnabled(usernameValid && nicknameValid);
}
