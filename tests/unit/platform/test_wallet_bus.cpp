/**
 * @file tests/unit/platform/test_wallet_bus.cpp
 * @brief Test how a detached desktop's bus reaches the host's wallet daemon.
 */
#include "../../tests_common.h"

#include <src/platform/linux/wallet_bus.h>

namespace wallet_bus = platf::wallet_bus;

TEST(WalletBus, TheDesktopsServiceDirectoryComesBeforeTheSystems) {
  const auto config = wallet_bus::bus_config("/run/user/1000/hermes/sessions/hermes-s4/wallet-bus", "/usr/share/dbus-1/session.conf");
  ASSERT_TRUE(config);
  const auto ours = config->find("<servicedir>/run/user/1000/hermes/sessions/hermes-s4/wallet-bus</servicedir>");
  const auto system = config->find("<include>/usr/share/dbus-1/session.conf</include>");
  ASSERT_NE(ours, std::string::npos);
  ASSERT_NE(system, std::string::npos);
  EXPECT_LT(ours, system);
}

TEST(WalletBus, AConfigurationPathThatIsNotPlainIsRefused) {
  EXPECT_FALSE(wallet_bus::bus_config("/run/user/1000/a<b", "/usr/share/dbus-1/session.conf"));
  EXPECT_FALSE(wallet_bus::bus_config("relative/dir", "/usr/share/dbus-1/session.conf"));
  EXPECT_FALSE(wallet_bus::bus_config("/run/user/1000/dir", "/opt/my dbus/session.conf"));
}

TEST(WalletBus, EachWalletNameStartsTheBridgeForThatName) {
  // Haven, 2026-12-01: Brave in a detached desktop activated a second, locked
  // ksecretd and kwalletd6 on the desktop's bus while the host's ksecretd was
  // unlocked, and the second daemon rewrote kdewallet.kwl.
  EXPECT_EQ(wallet_bus::service_file("org.kde.kwalletd6", "/usr/bin/hermes-detached-session", "unix:path=/run/user/1000/bus"),
            "[D-BUS Service]\nName=org.kde.kwalletd6\nExec=/usr/bin/hermes-detached-session --wallet-bridge org.kde.kwalletd6 unix:path=/run/user/1000/bus\n");
}

TEST(WalletBus, OnlyWalletNamesAreBridged) {
  EXPECT_FALSE(wallet_bus::service_file("org.kde.plasmashell", "/usr/bin/hermes-detached-session", "unix:path=/run/user/1000/bus"));
  EXPECT_FALSE(wallet_bus::service_file("org.freedesktop.systemd1", "/usr/bin/hermes-detached-session", "unix:path=/run/user/1000/bus"));
}

TEST(WalletBus, AnExecLineThatWouldNotSurviveIsRefused) {
  EXPECT_FALSE(wallet_bus::service_file("org.kde.kwalletd6", "/opt/my tools/hermes-detached-session", "unix:path=/run/user/1000/bus"));
  EXPECT_FALSE(wallet_bus::service_file("org.kde.kwalletd6", "hermes-detached-session", "unix:path=/run/user/1000/bus"));
  EXPECT_FALSE(wallet_bus::service_file("org.kde.kwalletd6", "/usr/bin/hermes-detached-session", "unix:path=/tmp/a b"));
  EXPECT_FALSE(wallet_bus::service_file("org.kde.kwalletd6", "/usr/bin/hermes-detached-session", ""));
}

TEST(WalletBus, TheSystemsOwnDaemonIsFoundFromItsServiceFile) {
  const auto exec = wallet_bus::service_exec("[D-BUS Service]\nName=org.kde.kwalletd6\nExec=/usr/bin/kwalletd6\n", "org.kde.kwalletd6");
  ASSERT_TRUE(exec);
  EXPECT_EQ(*exec, (std::vector<std::string> {"/usr/bin/kwalletd6"}));
  const auto keyring = wallet_bus::service_exec("[D-BUS Service]\nName=org.freedesktop.secrets\nExec=/usr/bin/gnome-keyring-daemon --start --foreground --components=secrets\n", "org.freedesktop.secrets");
  ASSERT_TRUE(keyring);
  EXPECT_EQ(keyring->size(), 4u);
}

TEST(WalletBus, ASystemServiceFileForAnotherNameOrWithAnUnclearCommandIsNotUsed) {
  EXPECT_FALSE(wallet_bus::service_exec("[D-BUS Service]\nName=org.kde.kwalletd5\nExec=/usr/bin/kwalletd6\n", "org.kde.kwalletd6"));
  EXPECT_FALSE(wallet_bus::service_exec("[D-BUS Service]\nName=org.kde.kwalletd6\nExec=kwalletd6\n", "org.kde.kwalletd6"));
  EXPECT_FALSE(wallet_bus::service_exec("[D-BUS Service]\nName=org.kde.kwalletd6\nExec=/bin/sh -c \"kwalletd6\"\n", "org.kde.kwalletd6"));
  EXPECT_FALSE(wallet_bus::service_exec("[Other]\nName=org.kde.kwalletd6\nExec=/usr/bin/kwalletd6\n", "org.kde.kwalletd6"));
}
