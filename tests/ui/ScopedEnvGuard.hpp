/**
 * @file ScopedEnvGuard.hpp
 * @brief RAII environment variable guard shared by `tests/ui/` offscreen test suites.
 */

#pragma once

#include <QByteArray>
#include <QtEnvironmentVariables>

namespace gridlock::ui_test {

class ScopedEnvGuard {
 public:
  ScopedEnvGuard(const char* name, const QByteArray& value)
      : m_name(name), m_hadPrev(qEnvironmentVariableIsSet(name)), m_prev(qgetenv(name)) {
    qputenv(name, value);
  }
  explicit ScopedEnvGuard(const char* name)
      : m_name(name), m_hadPrev(qEnvironmentVariableIsSet(name)), m_prev(qgetenv(name)) {
    qunsetenv(name);
  }
  ~ScopedEnvGuard() {
    if (m_hadPrev) qputenv(m_name, m_prev);
    else qunsetenv(m_name);
  }

 private:
  const char* m_name;
  bool m_hadPrev;
  QByteArray m_prev;
};

}  // namespace gridlock::ui_test
