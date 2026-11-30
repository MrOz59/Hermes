/**
 * @file tests/unit/test_system_tray.cpp
 * @brief What Hermes records for hermes-tray to show.
 */
#include "../tests_common.h"

#include <cstdint>
#include <limits>
#include <src/system_tray.h>
#include <string>

namespace {
  /// The newest notification number so far; the state is shared by the whole suite.
  std::uint64_t last_seq() {
    return system_tray::status(std::numeric_limits<std::uint64_t>::max())["next"].get<std::uint64_t>() - 1;
  }
}  // namespace

TEST(SystemTray, AnAppIsShownWhilePlayingAndForgottenWhenItStops) {
  const auto before = last_seq();
  system_tray::update_tray_playing("Desktop");
  auto status = system_tray::status(before);
  EXPECT_EQ(status["icon"], "playing");
  EXPECT_EQ(status["app"], "Desktop");
  ASSERT_EQ(status["notifications"].size(), 1u);
  EXPECT_EQ(status["notifications"][0]["title"], "App launched");
  EXPECT_EQ(status["notifications"][0]["text"], "Desktop launched.");
  EXPECT_EQ(status["notifications"][0]["seq"], before + 1);

  system_tray::update_tray_pausing("Desktop");
  EXPECT_EQ(system_tray::status(before)["icon"], "pausing");
  EXPECT_EQ(system_tray::status(before)["app"], "Desktop");

  system_tray::update_tray_stopped("Desktop");
  status = system_tray::status(before + 2);
  EXPECT_EQ(status["icon"], "idle");
  EXPECT_EQ(status["app"], "");
  ASSERT_EQ(status["notifications"].size(), 1u);
  EXPECT_EQ(status["notifications"][0]["text"], "Streaming stopped for Desktop");
}

TEST(SystemTray, ClickingANotificationDoesWhatItSays) {
  const auto before = last_seq();
  system_tray::update_tray_require_pin();
  system_tray::update_tray_launch_error("Game", 3);
  system_tray::update_tray_session_error("No display is attached.");
  system_tray::update_tray_paired("Phone");

  const auto notifications = system_tray::status(before)["notifications"];
  ASSERT_EQ(notifications.size(), 4u);
  EXPECT_EQ(notifications[0]["icon"], "locked");
  EXPECT_EQ(notifications[0]["action"], "open_ui");
  EXPECT_EQ(notifications[0]["path"], "/pin#PIN");
  EXPECT_EQ(notifications[1]["action"], "close_app");
  EXPECT_EQ(notifications[1]["text"], "Application Game exited too fast with code 3. Click here to terminate the stream.");
  EXPECT_EQ(notifications[2]["action"], "open_ui");
  EXPECT_EQ(notifications[2]["path"], "");
  EXPECT_EQ(notifications[3]["action"], "");
}

TEST(SystemTray, OnlyNewerNotificationsAreReturnedAndTheOldestAreDropped) {
  const auto before = last_seq();
  for (int index = 0; index < 40; ++index) {
    system_tray::update_tray_client_connected("Client " + std::to_string(index));
  }
  const auto all = system_tray::status(before)["notifications"];
  ASSERT_EQ(all.size(), 32u);
  EXPECT_EQ(all.front()["text"], "Client 8 has connected to the session.");
  EXPECT_EQ(all.back()["text"], "Client 39 has connected to the session.");

  const auto latest = system_tray::status(before + 39)["notifications"];
  ASSERT_EQ(latest.size(), 1u);
  EXPECT_EQ(latest[0]["seq"], before + 40);
  EXPECT_TRUE(system_tray::status(before + 40)["notifications"].empty());
}

TEST(SystemTray, AClientsNameNeverBreaksTheStatus) {
  const auto before = last_seq();
  system_tray::update_tray_paired(std::string {"Ph\xff\xfe" "one"});
  system_tray::update_tray_client_connected(std::string(1000, 'x'));
  const auto status = system_tray::status(before);
  EXPECT_NO_THROW(static_cast<void>(status.dump()));
  ASSERT_EQ(status["notifications"].size(), 2u);
  EXPECT_LT(status["notifications"][1]["text"].get<std::string>().size(), 200u);
}

TEST(SystemTray, TheInstanceStaysTheSameWhileHermesRuns) {
  const auto instance = system_tray::status(0)["instance"].get<std::string>();
  EXPECT_FALSE(instance.empty());
  EXPECT_EQ(system_tray::status(0)["instance"], instance);
}
