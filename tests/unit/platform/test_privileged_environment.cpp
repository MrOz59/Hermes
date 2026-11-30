/**
 * @file tests/unit/platform/test_privileged_environment.cpp
 * @brief GUI module variables are removed before Hermes runs with capabilities.
 */
#include "../../tests_common.h"

#include <cstdlib>
#include <optional>
#include <src/platform/linux/privileged_environment.h>
#include <string>
#include <utility>

namespace {
  namespace env = platf::privileged_environment;

  /// Sets a variable and puts back what it was: the suites that start the
  /// platform later in this process pick a capture source from it.
  class scoped_env {
  public:
    scoped_env(std::string name, const char *value):
        name_ {std::move(name)} {
      if (const char *previous = std::getenv(name_.c_str())) {
        previous_ = previous;
      }
      ::setenv(name_.c_str(), value, 1);
    }

    ~scoped_env() {
      if (previous_) {
        ::setenv(name_.c_str(), previous_->c_str(), 1);
      } else {
        ::unsetenv(name_.c_str());
      }
    }

    scoped_env(const scoped_env &) = delete;
    scoped_env &operator=(const scoped_env &) = delete;

  private:
    std::string name_;
    std::optional<std::string> previous_;
  };
}  // namespace

TEST(PrivilegedEnvironment, EveryModuleVariableIsRemoved) {
  for (const auto variable : env::module_variables) {
    ASSERT_EQ(::setenv(std::string {variable}.c_str(), "/tmp/untrusted", 1), 0);
  }
  ASSERT_TRUE(env::sanitize());
  for (const auto variable : env::module_variables) {
    EXPECT_EQ(std::getenv(std::string {variable}.c_str()), nullptr) << variable;
  }
}

TEST(PrivilegedEnvironment, OtherVariablesAreKept) {
  const scoped_env kept {"HERMES_TEST_KEPT", "yes"};
  const scoped_env wayland_display {"WAYLAND_DISPLAY", "wayland-0"};
  ASSERT_TRUE(env::sanitize());
  EXPECT_STREQ(std::getenv("HERMES_TEST_KEPT"), "yes");
  EXPECT_STREQ(std::getenv("WAYLAND_DISPLAY"), "wayland-0");
}

TEST(PrivilegedEnvironment, NothingToRemoveIsFine) {
  ASSERT_TRUE(env::sanitize());
  EXPECT_TRUE(env::sanitize());
}
