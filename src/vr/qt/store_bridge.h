// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the settings store (vr/settings_store.h) seen from Qt. A change from any thread (the VR
// menu's, on the XR thread) reaches the Qt pages as a queued signal on the bridge's thread: a job,
// not a poll (PLAN.md, "Menus: VR and Qt").

#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

#include "vr/settings_store.h"

namespace PSXR::VR::QtUi
{
class StoreBridge final : public QObject
{
  Q_OBJECT

public:
  explicit StoreBridge(SettingsStore& store, QObject* parent = nullptr);
  ~StoreBridge() override;

  SettingsStore& Store() const { return m_store; }

Q_SIGNALS:
  // On the bridge's thread, after the store changed.
  void changed(const QString& key);

private:
  SettingsStore& m_store;
  int m_subscription = 0;
};
}  // namespace PSXR::VR::QtUi
