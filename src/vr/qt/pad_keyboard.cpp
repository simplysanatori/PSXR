// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: see pad_keyboard.h. Azahar VR's frame_pad_keyboard.cpp (c00087c07); PSXR's changes:
// the namespace, Qt's keywords off (Q_EMIT), the log line through vr/log.h.

#include "vr/qt/pad_keyboard.h"
#include "vr/log.h"

#include <QtCore/QPointer>
#include <QtGui/QValidator>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

namespace PSXR::VR::QtUi
{
PadKeyboard::PadKeyboard(QLineEdit* field) : QDialog(field->window()) {
    setObjectName(QStringLiteral("FramePadKeyboard"));
    setWindowTitle(field->window()->windowTitle());
    auto* layout = new QVBoxLayout(this);
    text = new QLineEdit(field->text());
    text->setFocusPolicy(Qt::ClickFocus); // the keys are the pad's stops
    text->setEchoMode(field->echoMode());
    text->setMaxLength(field->maxLength());
    text->setValidator(field->validator());
    layout->addWidget(text);

    auto* grid = new QGridLayout;
    static const char* const kRows[] = {"1234567890", "qwertyuiop", "asdfghjkl:", "zxcvbnm.-/",
                                        "@_!?#&+=,;"};
    int row = 0;
    for (const char* keys : kRows) {
        int col = 0;
        for (const char* k = keys; *k; ++k, ++col) {
            const QString ch{QLatin1Char(*k)};
            // "&" marks a shortcut in a button's text: "&&" shows one
            auto* key = new QPushButton(ch == QStringLiteral("&") ? QStringLiteral("&&") : ch);
            key->setAutoDefault(false);
            key->setMinimumWidth(40);
            connect(key, &QPushButton::clicked, this, [this, ch] { Type(ch); });
            grid->addWidget(key, row, col);
            if (QChar::fromLatin1(*k).isLetter()) {
                letters.push_back(key);
            }
        }
        row++;
    }
    layout->addLayout(grid);

    auto* edit_row = new QHBoxLayout;
    shift = new QPushButton(tr("Shift"));
    shift->setCheckable(true);
    shift->setAutoDefault(false);
    connect(shift, &QPushButton::toggled, this, &PadKeyboard::SetShift);
    auto* space = new QPushButton(tr("Space"));
    space->setAutoDefault(false);
    connect(space, &QPushButton::clicked, this, [this] { Type(QStringLiteral(" ")); });
    auto* erase = new QPushButton(tr("Delete"));
    erase->setAutoDefault(false);
    connect(erase, &QPushButton::clicked, this, [this] { text->backspace(); });
    edit_row->addWidget(shift);
    edit_row->addWidget(space, 1);
    edit_row->addWidget(erase);
    layout->addLayout(edit_row);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    // The first key has the focus, so the D-pad starts on the keys.
    if (auto* first = grid->itemAtPosition(0, 0)) {
        first->widget()->setFocus(Qt::TabFocusReason);
    }
}

void PadKeyboard::Type(const QString& key) {
    text->insert(shifted ? key.toUpper() : key);
    if (shifted) {
        shift->setChecked(false); // one capital, as a phone's keyboard
    }
}

void PadKeyboard::SetShift(bool on) {
    shifted = on;
    for (QPushButton* key : letters) {
        key->setText(on ? key->text().toUpper() : key->text().toLower());
    }
}

void PadKeyboard::Edit(QLineEdit* field) {
    if (!field || field->isReadOnly() || !field->isEnabled()) {
        return;
    }
    auto* keyboard = new PadKeyboard(field);
    keyboard->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QLineEdit> target{field};
    connect(keyboard, &QDialog::accepted, keyboard, [keyboard, target] {
        if (!target) {
            return;
        }
        QString value = keyboard->text->text();
        if (const QValidator* v = target->validator()) {
            int pos = 0;
            if (v->validate(value, pos) == QValidator::Invalid) {
                VR_LOG_INFO("xr: windows: the typed text does not fit the field, kept");
                return;
            }
        }
        target->setText(value);
        Q_EMIT target->textEdited(value); // as typing would (dialogs that watch it update)
        target->setFocus(Qt::TabFocusReason);
    });
    keyboard->open();
}
}  // namespace PSXR::VR::QtUi
