#pragma once

#include <QString>
#include <QStringList>

namespace gridlock::core {

struct LayoutProfile {
  QString id;
  QString name;
  bool isBuiltIn = false;
  QString windowStateBase64;
  QStringList visibleDocks;
};

}  // namespace gridlock::core
