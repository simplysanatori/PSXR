// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/achievements_page.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStyle>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>

#include "vr/achievements/achievement_words.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

namespace PSXR::VR::QtUi
{
namespace Ach = Achievements;
namespace Words = Achievements::Words;

namespace
{
QString Text(const std::string& text)
{
  return QString::fromUtf8(text);
}

/// A tooltip of plain text: Qt reads one as HTML when it looks like it.
QString Tip(const std::string& text)
{
  return QStringLiteral("<qt>%1</qt>").arg(Text(text).toHtmlEscaped());
}

QLabel* Plain(QWidget* parent, const char* text = "")
{
  auto* label = new QLabel(QString::fromUtf8(text), parent);
  label->setTextFormat(Qt::PlainText); // names come from the server
  return label;
}

QLabel* Heading(QWidget* parent, const char* text)
{
  QLabel* label = Plain(parent, text);
  QFont font = label->font();
  font.setBold(true);
  label->setFont(font);
  return label;
}
}  // namespace

AchievementsPage::AchievementsPage(bool with_list, QWidget* parent) : QWidget(parent)
{
  auto* column = new QVBoxLayout(this);
  column->addWidget(Heading(this, Words::kHeader));
  auto* account = new QHBoxLayout();
  column->addLayout(account);
  account->addWidget(Plain(this, Words::kAccount));
  m_account = new QPushButton(this);
  m_account->setFocusPolicy(Qt::StrongFocus);
  m_account->setAutoDefault(false);
  m_account->setAccessibleName(QString::fromUtf8(Words::kAccount));
  account->addWidget(m_account);
  account->addStretch(1);
  connect(m_account, &QPushButton::clicked, this, [this] {
    if (Ach::GetView()->user.empty())
      AskAccount();
    else
      Ach::SignOut();
    Read();
  });

  const auto add = [&](const char* name, const char* key, bool otherwise, const char* tip, bool needs_on = true) {
    auto* box = new QCheckBox(QString::fromUtf8(name), this);
    column->addWidget(box);
    m_rows.push_back({key, otherwise, tip, needs_on, box});
    connect(box, &QCheckBox::toggled, this, [this, key](bool on) {
      if (SettingsStore* settings = Ach::Settings())
        settings->Set(key, on);
      Read();
    });
  };
  add(Words::kAchievements, Keys::kAchievements, Keys::kAchievementsDefault, Words::kAchievementsTip, false);
  add(Words::kHardcore, Keys::kAchievementsHardcore, false, Words::kHardcoreTip);
  add(Words::kPopUps, Keys::kAchievementPopUps, Keys::kAchievementPopUpsDefault, Words::kPopUpsTip);
  if (Ach::HasUnlockSound())
    add(Words::kUnlockSound, Keys::kAchievementSound, Keys::kAchievementSoundDefault, Words::kUnlockSoundTip);
  if (with_list) // PCSX2's, for those who know them
  {
    add(Words::kEncore, Keys::kAchievementsEncore, false, Words::kEncoreTip);
    add(Words::kSpectator, Keys::kAchievementsSpectator, false, Words::kSpectatorTip);
    add(Words::kUnofficial, Keys::kAchievementsUnofficial, false, Words::kUnofficialTip);

    m_game = Heading(this, Words::kList);
    column->addWidget(m_game);
    m_summary = Plain(this);
    column->addWidget(m_summary);
    m_list = new QTreeWidget(this);
    m_list->setColumnCount(3);
    m_list->setHeaderHidden(true);
    m_list->setRootIsDecorated(false);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setAccessibleName(QString::fromUtf8(Words::kList));
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    column->addWidget(m_list, 1);
  }
  m_message = Plain(this);
  column->addWidget(m_message);
  if (!with_list)
    column->addStretch(1);
  Read();
}

QCheckBox* AchievementsPage::Switch(const char* key) const
{
  for (const Row& row : m_rows)
    if (std::string_view(row.key) == key)
      return row.box;
  return nullptr;
}

void AchievementsPage::AskAccount()
{
  // A dialog with no event loop here; A on a field opens the pad's keyboard (PadNav).
  auto* dialog = new QDialog(this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(QString::fromUtf8(Words::kHeader));
  auto* form = new QFormLayout(dialog);
  const auto field = [&](const char* name, int max) {
    auto* edit = new QLineEdit(dialog);
    edit->setAccessibleName(QString::fromUtf8(name));
    edit->setMaxLength(max);
    edit->setMinimumWidth(320);
    form->addRow(QString::fromUtf8(name), edit);
    return edit;
  };
  QLineEdit* user = field(Words::kUserName, 64);
  QLineEdit* password = field(Words::kPassword, 256);
  password->setEchoMode(QLineEdit::Password);
  auto* buttons = new QHBoxLayout();
  form->addRow(buttons);
  buttons->addStretch(1);
  auto* no = new QPushButton(QString::fromUtf8(Words::kCancel), dialog);
  auto* yes = new QPushButton(QString::fromUtf8(Words::kSignIn), dialog);
  no->setAutoDefault(false);
  yes->setDefault(true);
  buttons->addWidget(no);
  buttons->addWidget(yes);
  connect(no, &QPushButton::clicked, dialog, &QDialog::reject);
  connect(yes, &QPushButton::clicked, dialog, &QDialog::accept);
  connect(dialog, &QDialog::accepted, this, [this, user, password] {
    Ach::SignIn(user->text().trimmed().toStdString(), password->text().toStdString());
    password->clear();
    Read();
  });
  user->setFocus();
  dialog->open();
}

void AchievementsPage::Read()
{
  const std::shared_ptr<const Ach::View> v = Ach::GetView();
  // The switches first: the VR menu changes them too.
  if (const SettingsStore* settings = Ach::Settings())
  {
    for (const Row& row : m_rows)
    {
      const QSignalBlocker quiet(row.box);
      row.box->setChecked(settings->GetBool(row.key, row.otherwise));
    }
  }
  if (v == m_view)
    return;
  if (m_view && v->messages != m_view->messages)
    m_message->setText(Text(v->message));
  const bool same_list = m_view && v->list == m_view->list;
  m_view = v;
  m_account->setText(QString::fromUtf8(v->signing_in      ? Words::kSigningIn
                                       : v->user.empty() ? Words::kSignIn
                                                         : Words::kSignOut));
  m_account->setEnabled(!v->signing_in);
  m_account->setToolTip(Tip(v->user.empty() ? std::string(Words::kAccountTip) : Words::SignedInAs(*v)));
  for (const Row& row : m_rows)
  {
    const char* const why = v->user.empty() ? Words::kSignInFirst : row.needs_on && !v->enabled ? Words::kTurnOnFirst : nullptr;
    row.box->setEnabled(!why);
    row.box->setToolTip(Tip(why ? why : row.tip));
  }
  if (!m_list)
    return;
  m_game->setText(v->game.empty() ? QString::fromUtf8(Words::kList) : Text(v->game));
  m_summary->setText(Text(v->user.empty() ? std::string(Words::kSignInFirst)
                          : !v->enabled   ? std::string(Words::kTurnOnFirst)
                          : !v->playing   ? std::string(Words::kNoGameTip)
                          : v->list.empty() ? Words::NoList(*v)
                                            : Words::Summary(*v)));
  m_list->setVisible(!v->list.empty());
  if (same_list)
    return;
  const int at = m_list->currentIndex().row();
  m_list->clear();
  for (const Ach::Achievement& a : v->list)
  {
    auto* item = new QTreeWidgetItem(m_list);
    const std::string points = Words::Points(static_cast<int>(a.points));
    item->setText(0, Text(a.title));
    item->setText(1, Text(a.description));
    item->setText(2, Text(a.progress.empty() ? points : a.progress + ", " + points));
    if (a.unlocked)
      item->setIcon(0, style()->standardIcon(QStyle::SP_DialogApplyButton));
    item->setToolTip(1, Tip(a.unsupported ? std::string(Words::kUnsupported) : a.description));
    item->setDisabled(a.unsupported);
  }
  if (at >= 0 && at < m_list->topLevelItemCount())
    m_list->setCurrentItem(m_list->topLevelItem(at));
}

void AchievementsPage::showEvent(QShowEvent* event)
{
  QWidget::showEvent(event);
  Read();
  if (!m_timer)
    m_timer = startTimer(200);
}

void AchievementsPage::hideEvent(QHideEvent* event)
{
  QWidget::hideEvent(event);
  if (m_timer)
    killTimer(m_timer);
  m_timer = 0;
}

void AchievementsPage::timerEvent(QTimerEvent*)
{
  Read();
}
}  // namespace PSXR::VR::QtUi
