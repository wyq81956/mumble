// Copyright The Mumble Developers. All rights reserved.
// Use of this source code is governed by a BSD-style license
// that can be found in the LICENSE file at the root of the
// Mumble source tree or at <https://www.mumble.info/LICENSE>.

#ifndef MUMBLE_MUMBLE_DISPLAYNICKNAMEDIALOG_H_
#define MUMBLE_MUMBLE_DISPLAYNICKNAMEDIALOG_H_

#include <QtWidgets/QDialog>

class QLabel;
class QLineEdit;
class QPushButton;

class DisplayNicknameDialog : public QDialog {
	Q_OBJECT
	Q_DISABLE_COPY(DisplayNicknameDialog)

public:
	enum Mode {
		InitialIdentity,
		EditServerNickname,
	};

	DisplayNicknameDialog(Mode mode, const QString &username, const QString &nickname, QWidget *parent = nullptr);

	QString username() const;
	QString nickname() const;

private:
	Mode m_mode;
	QLineEdit *m_usernameEdit;
	QLineEdit *m_nicknameEdit;
	QLabel *m_errorLabel;
	QPushButton *m_okButton;

	void updateValidation();
};

#endif // MUMBLE_MUMBLE_DISPLAYNICKNAMEDIALOG_H_
