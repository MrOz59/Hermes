/**
 * @file tests/unit/platform/test_prelogin.cpp
 * @brief Test the setup and the checks for reaching a host before login.
 *
 * `hermes --prelogin enable` rewrites the unit Hermes starts from, and the
 * checks decide whether a host is told it will be reachable after a reboot
 * with nobody at it. A wrong unit keeps Hermes from starting; a wrong "ready"
 * is found out with the machine already out of reach.
 */
#include "../../tests_common.h"

#include <src/platform/linux/prelogin.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

using namespace platf::prelogin;

namespace {
  namespace fs = std::filesystem;

  /** The unit the Arch package installs, comments and all. */
  constexpr const char *packaged_unit = R"([Unit]
Description=Self-hosted game stream host for Hestia and Artemis
StartLimitIntervalSec=500
StartLimitBurst=5
# Start only once the graphical session is up, and stop when it goes away.
After=graphical-session.target
PartOf=graphical-session.target
Wants=graphical-session.target

[Service]
# Give the compositor a moment to finish coming up before we launch.
ExecStartPre=/bin/sleep 5
ExecStart=/usr/bin/hermes

ExecStopPost=-/usr/bin/hermes-monitor-recovery
Restart=on-failure
RestartSec=5s

[Install]
# Two targets, because no single one is reached by every session type.
WantedBy=graphical-session.target xdg-desktop-autostart.target
)";

  bool has_line(const std::string &text, const std::string &line) {
    return ("\n" + text + "\n").find("\n" + line + "\n") != std::string::npos;
  }

  /** A host with everything in place. */
  facts_t ready_host() {
    facts_t facts;
    facts.user = "ana";
    facts.unit_name = "hermes.service";
    facts.unit_from_boot = true;
    facts.unit_generated = true;
    facts.unit_enabled = true;
    facts.linger = true;
    facts.display_manager = "sddm";
    facts.sddm = sddm_settings_t {"wayland", ""};
    facts.input_without_session = true;
    facts.virtual_display_backend = "hermes_kms";
    facts.hermes_kms_host_without_session = true;
    return facts;
  }

  const check_t &check(const report_t &report, const std::string &id) {
    const auto it = std::find_if(report.checks.begin(), report.checks.end(), [&id](const check_t &candidate) {
      return candidate.id == id;
    });
    EXPECT_NE(it, report.checks.end()) << "no check named " << id;
    return *it;
  }

  class PreloginHostAccess: public testing::Test {
  protected:
    void SetUp() override {
      auto pattern = (fs::temp_directory_path() / "hermes-prelogin-XXXXXX").string();
      const auto *directory = ::mkdtemp(pattern.data());
      ASSERT_NE(directory, nullptr);
      root = directory;
      fs::create_directories(root / "drm");
      fs::create_directories(root / "dri");
      fs::create_directories(root / "drivers" / "hermes-kms");
    }

    void TearDown() override {
      if (!root.empty()) {
        fs::remove_all(root);
      }
    }

    fs::path add_render_node(const char *name, const char *platform, const char *role, const char *access_uid = "") {
      const auto device = root / "platform" / platform;
      fs::create_directories(device);
      fs::create_directory_symlink(root / "drivers" / "hermes-kms", device / "driver");
      std::ofstream {device / "hermes_kms_role"} << role << '\n';
      std::ofstream {device / "hermes_kms_access_uid"} << access_uid << '\n';

      const auto entry = root / "drm" / name;
      fs::create_directory(entry);
      fs::create_directory_symlink(device, entry / "device");

      const auto node = root / "dri" / name;
      std::ofstream {node}.put('\n');
      fs::permissions(node, fs::perms::owner_read);
      return node;
    }

    fs::path root;
  };

}  // namespace

TEST_F(PreloginHostAccess, ChecksTheHostRenderNode) {
  add_render_node("renderD131", "hermes-kms.1", "session");
  const auto host = add_render_node("renderD130", "hermes-kms.0", "host");
  fs::permissions(host, fs::perms::none);
  EXPECT_EQ(hermes_kms_host_access(root / "drm", root / "dri"), false);

  fs::permissions(host, fs::perms::owner_read);
  EXPECT_EQ(hermes_kms_host_access(root / "drm", root / "dri"), true);
}

TEST_F(PreloginHostAccess, SkipsPrivateAndAssignedCards) {
  add_render_node("renderD130", "hermes-kms.0", "host", "1000");
  add_render_node("renderD131", "hermes-kms.1", "general");
  add_render_node("renderD132", "hermes-kms.2", "session");
  EXPECT_EQ(hermes_kms_host_access(root / "drm", root / "dri"), std::nullopt);
}

TEST_F(PreloginHostAccess, RecognizesTheLegacyStaticCard) {
  add_render_node("renderD130", "hermes-kms", "general");
  EXPECT_EQ(hermes_kms_host_access(root / "drm", root / "dri"), true);
}

TEST(PreloginUnit, TheServiceIsKeptAsPackaged) {
  const auto unit = from_boot_unit(packaged_unit, "/usr/lib/systemd/user/hermes.service");

  EXPECT_TRUE(has_line(unit, "ExecStartPre=/bin/sleep 5"));
  EXPECT_TRUE(has_line(unit, "ExecStart=/usr/bin/hermes"));
  EXPECT_TRUE(has_line(unit, "ExecStopPost=-/usr/bin/hermes-monitor-recovery"));
  EXPECT_TRUE(has_line(unit, "Restart=always"));
  EXPECT_TRUE(has_line(unit, "StartLimitBurst=5"));
}

TEST(PreloginUnit, NothingTiesItToTheGraphicalSession) {
  // Wants=graphical-session.target pulled in at boot would mark a graphical
  // session as running with none behind it.
  const auto unit = from_boot_unit(packaged_unit, "/usr/lib/systemd/user/hermes.service");

  EXPECT_EQ(unit.find("graphical-session"), std::string::npos);
  EXPECT_EQ(unit.find("xdg-desktop-autostart"), std::string::npos);
  EXPECT_EQ(unit.find("PartOf="), std::string::npos);
}

TEST(PreloginUnit, ItStartsWithTheUserManager) {
  const auto unit = from_boot_unit(packaged_unit, "/usr/lib/systemd/user/hermes.service");

  EXPECT_TRUE(has_line(unit, "[Install]"));
  EXPECT_TRUE(has_line(unit, "WantedBy=default.target"));
  EXPECT_EQ(unit.find("WantedBy=", unit.find("WantedBy=default.target") + 1), std::string::npos);
}

TEST(PreloginUnit, OtherDependenciesOnTheSameLineSurvive) {
  const auto unit = from_boot_unit(
    "[Unit]\nAfter=network-online.target graphical-session.target pipewire.service\nWants=graphical-session.target\n"
    "[Service]\nExecStart=/usr/bin/hermes\n",
    "/x"
  );

  EXPECT_TRUE(has_line(unit, "After=network-online.target pipewire.service"));
  EXPECT_EQ(unit.find("Wants="), std::string::npos);
}

TEST(PreloginUnit, AUnitWithNoRestartPolicyGetsOne) {
  // Hermes leaves with the compositor at logout and has to come back for the
  // login screen.
  const auto unit = from_boot_unit("[Unit]\nDescription=x\n[Service]\nExecStart=/usr/bin/hermes\n", "/x");

  EXPECT_TRUE(has_line(unit, "Restart=always"));
  EXPECT_TRUE(has_line(unit, "WantedBy=default.target"));
  EXPECT_LT(unit.find("Restart=always"), unit.find("[Install]"));
}

TEST(PreloginUnit, AnyRestartPolicyBecomesAlways) {
  const auto unit = from_boot_unit("[Service]\nExecStart=/usr/bin/hermes\nRestart=on-failure\nRestartSec=5s\n", "/x");

  EXPECT_TRUE(has_line(unit, "Restart=always"));
  EXPECT_FALSE(has_line(unit, "Restart=on-failure"));
  EXPECT_EQ(unit.find("Restart="), unit.rfind("Restart="));
  EXPECT_TRUE(has_line(unit, "RestartSec=5s"));
}

TEST(PreloginUnit, TheFlatpakStartAndStopCommandsCarryOver) {
  const auto unit = from_boot_unit(
    "[Unit]\nPartOf=graphical-session.target\n[Service]\n"
    "ExecStart=flatpak run --command=sunshine dev.lizardbyte.app.Sunshine\n"
    "ExecStop=flatpak kill dev.lizardbyte.app.Sunshine\nRestart=on-failure\n"
    "[Install]\nWantedBy=xdg-desktop-autostart.target\n",
    "/x"
  );

  EXPECT_TRUE(has_line(unit, "ExecStart=flatpak run --command=sunshine dev.lizardbyte.app.Sunshine"));
  EXPECT_TRUE(has_line(unit, "ExecStop=flatpak kill dev.lizardbyte.app.Sunshine"));
}

TEST(PreloginUnit, WhatItWroteIsRecognisedAndWhatSomeoneElseWroteIsNot) {
  EXPECT_TRUE(is_generated_unit(from_boot_unit(packaged_unit, "/usr/lib/systemd/user/hermes.service")));
  EXPECT_FALSE(is_generated_unit(packaged_unit));
  EXPECT_FALSE(is_generated_unit("# my own override\n[Service]\nExecStart=/home/me/hermes\n"));
}

TEST(PreloginUnit, GeneratingFromItsOwnOutputChangesNothingButTheHeader) {
  const auto once = from_boot_unit(packaged_unit, "/a");
  const auto twice = from_boot_unit(once, "/a");

  EXPECT_EQ(once, twice);
}

TEST(PreloginUnit, AUnitIsJudgedByWhatItWaitsForNotByWhoWroteIt) {
  EXPECT_TRUE(unit_waits_for_session(packaged_unit));
  EXPECT_FALSE(unit_waits_for_session(from_boot_unit(packaged_unit, "/x")));
  // Someone's own override that starts at boot is as good as the generated one.
  EXPECT_FALSE(unit_waits_for_session("[Service]\nExecStart=/home/me/hermes\n[Install]\nWantedBy=default.target\n"));
  // A target named only in a comment is not a dependency.
  EXPECT_FALSE(unit_waits_for_session("# no longer After=graphical-session.target\n[Service]\nExecStart=/usr/bin/hermes\n"));
  EXPECT_TRUE(unit_waits_for_session("[Install]\nWantedBy=xdg-desktop-autostart.target\n"));
}

TEST(PreloginChecks, AUnitOfTheUsersOwnThatStartsAtBootCounts) {
  auto facts = ready_host();
  facts.unit_generated = false;

  const auto report = assess(facts);

  EXPECT_TRUE(report.enabled);
  EXPECT_TRUE(report.ready);
  EXPECT_NE(check(report, "unit").detail.find("of your own"), std::string::npos);
}

TEST(PreloginChecks, AnOverrideThatStillWaitsForTheSessionDoesNot) {
  auto facts = ready_host();
  facts.unit_from_boot = false;
  facts.unit_generated = false;

  EXPECT_FALSE(assess(facts).enabled);
  EXPECT_EQ(check(assess(facts), "unit").state, state_e::missing);
}

TEST(SddmSettings, TheGreeterIsX11UnlessSomethingSaysOtherwise) {
  EXPECT_EQ(sddm_settings({"[Theme]\nCurrent=breeze\n"}).display_server, "");
}

TEST(SddmSettings, ALaterFileHasTheLastWord) {
  // This is the machine the feature was developed on: the directory says
  // wayland, and /etc/sddm.conf, read last, says x11.
  const auto settings = sddm_settings({
    "[General]\nDisplayServer=wayland\n",
    "[General]\nDisplayServer=x11\nNumlock=on\n",
  });

  EXPECT_EQ(settings.display_server, "x11");
}

TEST(SddmSettings, SectionsAndKeysAreReadWhateverTheirCase) {
  const auto settings = sddm_settings({"# a comment\n[general]\n displayserver = Wayland \n"});

  EXPECT_EQ(settings.display_server, "wayland");
}

TEST(SddmSettings, AKeyOnlyCountsInItsOwnSection) {
  const auto settings = sddm_settings({"[X11]\nDisplayServer=wayland\n[Users]\nUser=ana\n"});

  EXPECT_EQ(settings.display_server, "");
  EXPECT_EQ(settings.autologin_user, "");
}

TEST(SddmSettings, AutologinIsOnWheneverAUserIsNamed) {
  // SDDM has no Enable= key: clearing User= is what turns autologin off.
  EXPECT_EQ(sddm_settings({"[Autologin]\nEnable=false\nUser=ana\nSession=plasma\n"}).autologin_user, "ana");
  EXPECT_EQ(sddm_settings({"[Autologin]\nUser=ana\n", "[Autologin]\nUser=\n"}).autologin_user, "");
}

TEST(PreloginChecks, AHostWithEverythingInPlaceIsReady) {
  const auto report = assess(ready_host());

  EXPECT_TRUE(report.enabled);
  EXPECT_TRUE(report.ready);
  for (const auto &entry : report.checks) {
    EXPECT_EQ(entry.state, state_e::ready) << entry.id;
    EXPECT_TRUE(entry.fix.empty()) << entry.id;
  }
}

TEST(PreloginChecks, AFreshInstallIsNotEnabledAndSaysHowToBe) {
  auto facts = ready_host();
  facts.unit_from_boot = false;
  facts.unit_generated = false;
  facts.unit_enabled = false;
  facts.linger = false;

  const auto report = assess(facts);

  EXPECT_FALSE(report.enabled);
  EXPECT_FALSE(report.ready);
  EXPECT_EQ(check(report, "unit").state, state_e::missing);
  EXPECT_NE(check(report, "unit").fix.find("hermes --prelogin enable"), std::string::npos);
  EXPECT_EQ(check(report, "linger").state, state_e::missing);
}

TEST(PreloginChecks, TheX11GreeterIsNamedAsTheObstacle) {
  auto facts = ready_host();
  facts.sddm = sddm_settings_t {"x11", ""};
  EXPECT_FALSE(assess(facts).ready);
  EXPECT_EQ(check(assess(facts), "greeter").state, state_e::missing);

  // Unset is X11 too: that is SDDM's default.
  facts.sddm = sddm_settings_t {"", ""};
  EXPECT_EQ(check(assess(facts), "greeter").state, state_e::missing);
}

TEST(PreloginChecks, AGreeterNobodyHasRunIsNotCalledReady) {
  auto facts = ready_host();
  facts.display_manager = "gdm";
  facts.sddm.reset();

  const auto report = assess(facts);

  EXPECT_FALSE(report.ready);
  EXPECT_EQ(check(report, "greeter").state, state_e::unknown);
}

TEST(PreloginChecks, PlasmaLoginManagersGreeterIsReady) {
  // #61: plasmalogin was reported as "has not been run with Hermes", though
  // its KWin greeter draws on a Hermes-KMS virtual display started before login.
  auto facts = ready_host();
  facts.display_manager = "plasmalogin";
  facts.sddm.reset();

  const auto report = assess(facts);

  EXPECT_TRUE(report.ready);
  EXPECT_EQ(check(report, "greeter").state, state_e::ready);
}

TEST(PreloginChecks, AutologinIsANoteAndNotAnObstacle) {
  auto facts = ready_host();
  facts.sddm = sddm_settings_t {"wayland", "ana"};

  const auto report = assess(facts);

  EXPECT_TRUE(report.ready);
  EXPECT_EQ(check(report, "autologin").state, state_e::note);
}

TEST(PreloginChecks, DevicesTheSeatGrantCoversAreNotEnough) {
  auto facts = ready_host();
  facts.input_without_session = false;
  facts.hermes_kms_host_without_session = false;

  const auto report = assess(facts);

  EXPECT_FALSE(report.ready);
  EXPECT_NE(check(report, "input").fix.find("usermod -aG input ana"), std::string::npos);
  EXPECT_NE(check(report, "virtual_display").fix.find("scripts/install.sh --prelogin-access"), std::string::npos);
}

TEST(PreloginChecks, OnlyHermesKmsHasBeenRunBeforeLogin) {
  auto facts = ready_host();
  facts.virtual_display_backend = "evdi";

  EXPECT_FALSE(assess(facts).ready);
  EXPECT_EQ(check(assess(facts), "virtual_display").state, state_e::missing);
}

TEST(PreloginChecks, WhatCouldNotBeReadIsNotCalledReady) {
  auto facts = ready_host();
  facts.linger.reset();

  const auto report = assess(facts);

  EXPECT_FALSE(report.ready);
  EXPECT_EQ(check(report, "linger").state, state_e::unknown);
}

TEST(PreloginLogoutScripts, AScriptThatStopsHermesIsFound) {
  EXPECT_TRUE(script_stops_hermes("#!/bin/sh\nsystemctl --user stop hermes.service >/dev/null 2>&1 || true\n"));
  EXPECT_TRUE(script_stops_hermes("systemctl --user stop hermes"));
  EXPECT_TRUE(script_stops_hermes("/usr/bin/systemctl --user stop \"sunshine.service\";\n"));
  EXPECT_TRUE(script_stops_hermes("echo bye; systemctl --user stop hermes&& exit 0\n"));
  EXPECT_TRUE(script_stops_hermes("systemctl --user disable --now hermes.service\n"));
  EXPECT_TRUE(script_stops_hermes("systemctl --user mask --now hermes\n"));
}

TEST(PreloginLogoutScripts, OtherScriptsAreLeftAlone) {
  EXPECT_FALSE(script_stops_hermes(""));
  EXPECT_FALSE(script_stops_hermes("# systemctl --user stop hermes.service\n"));
  EXPECT_FALSE(script_stops_hermes("systemctl --user start hermes.service\n"));
  EXPECT_FALSE(script_stops_hermes("systemctl --user stop hermes-monitor-watch.service\n"));
  EXPECT_FALSE(script_stops_hermes("systemctl --user stop pipewire.service\necho hermes\n"));
  EXPECT_FALSE(script_stops_hermes("systemctl --user stop pipewire.service; echo hermes\n"));
  // The pre-login unit comes back after these by itself.
  EXPECT_FALSE(script_stops_hermes("systemctl --user restart hermes || true\n"));
  EXPECT_FALSE(script_stops_hermes("systemctl --user kill hermes.service\n"));
  EXPECT_FALSE(script_stops_hermes("systemctl --user disable hermes.service\n"));
}

TEST(PreloginLogoutScripts, WhatPlasmaSkipsIsSkipped) {
  const auto dir = fs::temp_directory_path() / ("hermes-prelogin-logout-" + std::to_string(::getpid()));
  fs::create_directories(dir);
  const auto write = [&dir](const std::string &name, const std::string &text, bool executable = true) {
    std::ofstream {dir / name} << text;
    fs::permissions(dir / name, executable ? fs::perms::owner_all : fs::perms::owner_read | fs::perms::owner_write);
  };
  const std::string stops = "systemctl --user stop hermes.service\n";
  write("haven-hermes-logout.sh", stops);
  write("old.sh.bak", stops);
  write("edit.sh~", stops);
  write("unrelated.sh", "echo bye\n");
  write("not-executable.sh", stops, false);

  const auto found = logout_scripts_stopping_hermes({dir, dir / "missing"});

  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(fs::path {found.front()}.filename(), "haven-hermes-logout.sh");
  fs::remove_all(dir);
}

TEST(PreloginChecks, ALogoutScriptThatStopsHermesIsAnObstacle) {
  auto facts = ready_host();
  facts.logout_scripts = {"/home/ana/.config/plasma-workspace/shutdown/stop-hermes.sh"};

  const auto report = assess(facts);

  EXPECT_FALSE(report.ready);
  EXPECT_EQ(check(report, "logout_script").state, state_e::missing);
  EXPECT_NE(check(report, "logout_script").detail.find("stop-hermes.sh"), std::string::npos);
  EXPECT_NE(check(report, "logout_script").fix.find(".bak"), std::string::npos);
}

TEST(PreloginChecks, ALogoutScriptDoesNotMatterWithoutPrelogin) {
  auto facts = ready_host();
  facts.unit_enabled = false;
  facts.logout_scripts = {"/home/ana/.config/plasma-workspace/shutdown/stop-hermes.sh"};

  const auto report = assess(facts);

  EXPECT_TRUE(std::none_of(report.checks.begin(), report.checks.end(), [](const check_t &entry) {
    return entry.id == "logout_script";
  }));
}
