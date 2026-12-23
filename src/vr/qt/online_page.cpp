// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/online_page.h"

#include <QtGui/QFontMetrics>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>

#include "vr/online/key_files.h"
#include "vr/online/online_words.h"

namespace PSXR::VR::QtUi
{
namespace RomM = Online::RomM;
namespace Words = Online::Words;

namespace
{
QString Text(const std::string& text)
{
  return QString::fromUtf8(text);
}

QLabel* Plain(QWidget* parent, const QString& text = {})
{
  auto* label = new QLabel(text, parent);
  label->setTextFormat(Qt::PlainText); // names come from the server
  return label;
}

QLabel* Heading(QWidget* parent, const char* text)
{
  QLabel* label = Plain(parent, QString::fromUtf8(text));
  QFont font = label->font();
  font.setBold(true);
  label->setFont(font);
  return label;
}

QPushButton* Button(QWidget* parent, const char* text)
{
  auto* button = new QPushButton(QString::fromUtf8(text), parent);
  button->setFocusPolicy(Qt::StrongFocus);
  button->setAutoDefault(false);
  return button;
}

/// Changed only when it is another: the label's layout and a screen reader stay still.
template <typename T>
void SetText(T* widget, const std::string& text)
{
  if (const QString now = Text(text); widget->text() != now)
    widget->setText(now);
}

/// A tooltip of plain text: Qt reads one as HTML when it looks like it.
void SetTip(QWidget* widget, const std::string& text)
{
  const QString now = text.empty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(Text(text).toHtmlEscaped());
  if (widget->toolTip() != now)
    widget->setToolTip(now);
}
}  // namespace

OnlinePage::OnlinePage(QWidget* parent) : QWidget(parent)
{
  auto* outer = new QVBoxLayout(this);
  m_stack = new QStackedWidget(this);
  m_stack->addWidget(MakeFirst());
  m_stack->addWidget(MakeGames());
  outer->addWidget(m_stack, 1);
  m_message = Plain(this);
  outer->addWidget(m_message);
  Read();
}

QWidget* OnlinePage::MakeFirst()
{
  auto* first = new QWidget(this);
  auto* column = new QVBoxLayout(first);
  column->setContentsMargins(0, 0, 0, 0);
  const auto row = [first](QGridLayout* grid, int line, const char* name, QLabel** label) {
    auto* text = Plain(first, QString::fromUtf8(name));
    auto* button = Button(first, "");
    button->setAccessibleName(QString::fromUtf8(name));
    grid->addWidget(text, line, 0);
    grid->addWidget(button, line, 1, Qt::AlignLeft);
    grid->setColumnStretch(1, 1);
    text->setBuddy(button);
    if (label)
      *label = text;
    return button;
  };
  column->addWidget(Heading(first, Words::kGameCovers));
  auto* covers = new QGridLayout();
  column->addLayout(covers);
  QLabel* key_label = nullptr;
  m_key = row(covers, 0, Words::kCoverKey, &key_label);
  SetTip(m_key, Words::kCoverKeyTip);
  SetTip(key_label, Words::kCoverKeyTip);
  column->addWidget(Heading(first, Words::kRomM));
  auto* server = new QGridLayout();
  column->addLayout(server);
  m_server = row(server, 0, Words::kServer, &m_server_label);
  m_games = row(server, 1, Words::kGames, &m_games_label);
  column->addStretch(1);

  connect(m_key, &QPushButton::clicked, this, [this] {
    if (m_has_key)
      Online::SetSteamGridDbKey({});
    else
      Ask(Words::kCoverKey, Words::kDone, 256, true, [](const std::string& text) { RomM::AddCoverKey(text); });
    Read();
  });
  connect(m_server, &QPushButton::clicked, this, [this] {
    if (!m_view.server.empty())
      RomM::SetServer({});
    else
      Ask(Words::kServerAddress, Words::kDone, 200, false, [](const std::string& text) { RomM::SetServer(text); });
    Read();
  });
  connect(m_games, &QPushButton::clicked, this, [this] {
    m_was_signed_in = m_view.signed_in;
    if (m_view.signed_in)
      RomM::Browse(m_view.console, 0, {});
    else if (!m_view.connecting)
      RomM::ToggleSignIn();
    ShowGames(true);
  });
  return first;
}

QWidget* OnlinePage::MakeGames()
{
  auto* games = new QWidget(this);
  auto* column = new QVBoxLayout(games);
  column->setContentsMargins(0, 0, 0, 0);
  auto* head = new QHBoxLayout();
  column->addLayout(head);
  m_back = Button(games, "");
  m_back->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
  m_back->setAccessibleName(QStringLiteral("Back"));
  head->addWidget(m_back);
  connect(m_back, &QPushButton::clicked, this, [this] { ShowGames(false); });

  m_sign_title = Heading(games, Words::kSignInTitle);
  head->addWidget(m_sign_title);
  m_consoles = new QButtonGroup(this);
  m_consoles->setExclusive(true);
  for (int i = 0; i < RomM::ConsoleCount; i++)
  {
    QPushButton* console = Button(games, RomM::kConsoleNames[i]);
    console->setCheckable(true);
    m_consoles->addButton(console, i);
    head->addWidget(console);
  }
  connect(m_consoles, &QButtonGroup::idClicked, this, [this](int console) {
    if (console != m_view.console)
      RomM::Browse(console, 0, m_view.search);
    Read();
  });
  head->addStretch(1);
  m_search = Button(games, Words::kSearch);
  m_sign_out = Button(games, Words::kSignOut);
  m_sign_in = Button(games, Words::kSignIn);
  head->addWidget(m_search);
  head->addWidget(m_sign_out);
  head->addWidget(m_sign_in);
  connect(m_search, &QPushButton::clicked, this, [this] {
    // Pressed again, it is all of them.
    if (!m_view.search.empty())
      RomM::Browse(m_view.console, 0, {});
    else
      Ask(Words::kSearchRomM, Words::kSearch, 60, false, [](const std::string& text) {
        RomM::Browse(RomM::GetView().console, 0, std::string(Online::Trimmed(text)));
      });
    Read();
  });
  connect(m_sign_out, &QPushButton::clicked, this, [this] {
    RomM::SignOut();
    ShowGames(false);
  });
  connect(m_sign_in, &QPushButton::clicked, this, [this] {
    RomM::ToggleSignIn();
    Read();
  });

  m_signing = new QWidget(games);
  auto* lines = new QGridLayout(m_signing);
  lines->setContentsMargins(0, 0, 0, 0);
  lines->setColumnStretch(1, 1);
  for (int i = 0; i < 2; i++)
  {
    m_line_name[i] = Plain(m_signing);
    m_line_value[i] = Plain(m_signing);
    m_line_value[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lines->addWidget(m_line_name[i], i, 0);
    lines->addWidget(m_line_value[i], i, 1);
  }
  column->addWidget(m_signing);

  m_browsing = new QWidget(games);
  auto* list = new QVBoxLayout(m_browsing);
  list->setContentsMargins(0, 0, 0, 0);
  m_none = Plain(m_browsing);
  list->addWidget(m_none);
  for (int i = 0; i < RomM::kPerPage; i++)
  {
    Row& row = m_rows[static_cast<std::size_t>(i)];
    row.box = new QWidget(m_browsing);
    auto* line = new QHBoxLayout(row.box);
    line->setContentsMargins(0, 0, 0, 0);
    row.name = Plain(row.box);
    // A long name is cut by the label, never wider than the page.
    row.name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row.button = Button(row.box, "");
    row.button->setMinimumWidth(row.button->fontMetrics().horizontalAdvance(QStringLiteral("Downloading \u00B7 100%")) + 56);
    line->addWidget(row.name, 1);
    line->addWidget(row.button);
    list->addWidget(row.box);
    connect(row.button, &QPushButton::clicked, this, [this, i] { Press(i); });
  }
  m_pager = new QWidget(m_browsing);
  auto* foot = new QHBoxLayout(m_pager);
  foot->setContentsMargins(0, 0, 0, 0);
  foot->addStretch(1);
  m_previous = Button(m_pager, "");
  m_previous->setIcon(style()->standardIcon(QStyle::SP_ArrowLeft));
  m_previous->setAccessibleName(QStringLiteral("Previous"));
  m_page = Plain(m_pager);
  m_next = Button(m_pager, "");
  m_next->setIcon(style()->standardIcon(QStyle::SP_ArrowRight));
  m_next->setAccessibleName(QStringLiteral("Next"));
  foot->addWidget(m_previous);
  foot->addWidget(m_page);
  foot->addWidget(m_next);
  list->addWidget(m_pager);
  const auto turn = [this](int by) {
    const int to = m_view.page + by;
    if (to >= 0 && to < m_view.Pages())
      RomM::Browse(m_view.console, to, m_view.search);
    Read();
  };
  connect(m_previous, &QPushButton::clicked, this, [turn] { turn(-1); });
  connect(m_next, &QPushButton::clicked, this, [turn] { turn(1); });
  column->addWidget(m_browsing);
  column->addStretch(1);
  return games;
}

bool OnlinePage::OnGames() const
{
  return m_stack->currentIndex() == 1;
}

void OnlinePage::ShowGames(bool games)
{
  m_stack->setCurrentIndex(games ? 1 : 0);
  Read();
  // The pad's place: the button pressed is on the page that went.
  if (isVisible())
    (games ? m_back : m_games)->setFocus();
}

void OnlinePage::Press(int row)
{
  const RomM::View now = RomM::GetView();
  const auto n = static_cast<std::size_t>(row);
  // The row as it is shown: the list may be another by now.
  if (n < now.games.size() && now.games[n].name == m_rows[n].game.name)
  {
    if (now.downloading == row)
      RomM::CancelDownload();
    else
      RomM::Download(row);
  }
  Read();
}

void OnlinePage::Ask(const char* title, const char* yes, int max, bool secret,
                     std::function<void(const std::string&)> take)
{
  // A dialog of its own with no event loop here; A on the field opens the pad's keyboard (PadNav).
  auto* dialog = new QDialog(this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(QString::fromUtf8(title));
  auto* column = new QVBoxLayout(dialog);
  auto* field = new QLineEdit(dialog);
  field->setAccessibleName(QString::fromUtf8(title));
  field->setMaxLength(max);
  field->setMinimumWidth(420);
  if (secret)
    field->setEchoMode(QLineEdit::Password);
  column->addWidget(field);
  auto* buttons = new QHBoxLayout();
  column->addLayout(buttons);
  buttons->addStretch(1);
  QPushButton* no = Button(dialog, Words::kCancel);
  QPushButton* ok = Button(dialog, yes);
  ok->setDefault(true);
  buttons->addWidget(no);
  buttons->addWidget(ok);
  connect(no, &QPushButton::clicked, dialog, &QDialog::reject);
  connect(ok, &QPushButton::clicked, dialog, &QDialog::accept);
  connect(dialog, &QDialog::accepted, this, [this, field, take = std::move(take)] {
    const std::string text = field->text().toStdString();
    if (!Online::Trimmed(text).empty())
      take(text);
    Read();
  });
  field->setFocus();
  dialog->open();
}

void OnlinePage::Read()
{
  const RomM::View v = RomM::GetView();
  const bool has_key = !Online::SteamGridDbKey().empty();
  // Signed in with the page open: its games.
  if (OnGames() && isVisible() && v.signed_in && !m_was_signed_in)
  {
    m_was_signed_in = true;
    RomM::Browse(v.console, 0, {});
    Read();
    return;
  }
  m_was_signed_in = v.signed_in;
  if (m_read && v == m_view && has_key == m_has_key)
    return;
  if (m_read && v.messages != m_view.messages)
    SetText(m_message, v.message);
  m_read = true;
  m_view = v;
  m_has_key = has_key;
  QWidget* focus = window()->focusWidget();
  const bool had_focus = focus && isAncestorOf(focus);

  SetText(m_key, has_key ? Words::kRemove : Words::kAdd);
  SetText(m_server, v.server.empty() ? Words::kAdd : Words::kRemove);
  SetTip(m_server, v.server.empty() ? std::string(Words::kServerTip) : v.server + ".");
  m_server_label->setToolTip(m_server->toolTip());
  SetText(m_games, v.signed_in ? Words::kBrowse : Words::kSignIn);
  m_games->setEnabled(!v.server.empty());
  SetTip(m_games, v.server.empty() ? Words::kNoServerTip : Words::kGamesTip);
  m_games_label->setToolTip(m_games->toolTip());

  m_sign_title->setVisible(!v.signed_in);
  m_sign_in->setVisible(!v.signed_in);
  SetText(m_sign_in, v.connecting ? Words::kCancel : Words::kSignIn);
  m_signing->setVisible(!v.signed_in);
  const bool code = !v.code.empty();
  SetText(m_line_name[0], code ? Words::kAddress : v.connecting ? Words::kConnecting : "");
  SetText(m_line_value[0], code ? v.code_address : v.connecting ? v.server : std::string());
  SetText(m_line_name[1], code ? Words::kCode : "");
  SetText(m_line_value[1], v.code);

  m_browsing->setVisible(v.signed_in);
  for (QAbstractButton* b : m_consoles->buttons())
    b->setVisible(v.signed_in);
  if (QAbstractButton* b = m_consoles->button(v.console))
    b->setChecked(true);
  m_search->setVisible(v.signed_in);
  SetText(m_search, v.search.empty() ? Words::kSearch : Words::kClearSearch);
  SetTip(m_search, v.search.empty() ? std::string() : Words::SearchedFor(v.search));
  m_sign_out->setVisible(v.signed_in);
  m_none->setVisible(v.games.empty());
  SetText(m_none, Words::NoGames(v));
  for (std::size_t i = 0; i < m_rows.size(); i++)
  {
    Row& row = m_rows[i];
    const bool shown = i < v.games.size();
    row.box->setVisible(shown);
    row.game = shown ? v.games[i] : RomM::Game{};
    if (!shown)
      continue;
    const Words::GameLine line = Words::LineFor(v, static_cast<int>(i));
    SetText(row.name, row.game.name);
    SetText(row.button, line.value);
    row.button->setAccessibleName(Text(row.game.name));
    row.button->setIcon(style()->standardIcon(line.what == Words::GameLine::What::Stop      ? QStyle::SP_DialogCancelButton
                                              : line.what == Words::GameLine::What::Present ? QStyle::SP_DialogApplyButton
                                              : line.what == Words::GameLine::What::No ? QStyle::SP_MessageBoxInformation
                                                                                       : QStyle::SP_ArrowDown));
    row.button->setEnabled(line.enabled);
    SetTip(row.button, line.tip);
    // A name longer than its place is whole in its tooltip.
    SetTip(row.name, line.tip.empty() ? row.game.name : line.tip);
  }
  m_pager->setVisible(v.Pages() > 1);
  SetText(m_page, Words::PageText(v));
  m_previous->setEnabled(v.page > 0);
  m_next->setEnabled(v.page + 1 < v.Pages());

  // The pad's place when its button went or was greyed: Back is always there.
  if (had_focus && OnGames() && isVisible())
  {
    focus = window()->focusWidget();
    if (!focus || !isAncestorOf(focus) || !focus->isVisible() || !focus->isEnabled())
      m_back->setFocus();
  }
}

void OnlinePage::showEvent(QShowEvent* event)
{
  QWidget::showEvent(event);
  Read();
  if (!m_timer)
    m_timer = startTimer(200);
}

void OnlinePage::hideEvent(QHideEvent* event)
{
  QWidget::hideEvent(event);
  if (m_timer)
    killTimer(m_timer);
  m_timer = 0;
}

void OnlinePage::timerEvent(QTimerEvent*)
{
  Read();
}
}  // namespace PSXR::VR::QtUi
