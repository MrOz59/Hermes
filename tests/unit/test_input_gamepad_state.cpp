/**
 * @file tests/unit/test_input_gamepad_state.cpp
 * @brief Validate launch-helper gamepad snapshot lifetime and hot-plug updates.
 */
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <src/input_gamepad_state.h>

namespace {
  namespace fs = std::filesystem;
  using json = nlohmann::json;

  class GamepadStateFileTest: public testing::Test {
  protected:
    void SetUp() override {
      auto pattern = (fs::temp_directory_path() / "hermes-gamepads-test-XXXXXX").string();
      ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
      runtime = pattern;
    }

    void TearDown() override {
      if (!runtime.empty()) {
        fs::remove(runtime);
      }
    }

    fs::path runtime;
  };

  json read_snapshot(const input::gamepad_state_file_t &state) {
    std::ifstream file {state.path()};
    return json::parse(file);
  }

  json controller(unsigned index, const char *state) {
    return {{"client_index", index}, {"state", state}};
  }

  TEST_F(GamepadStateFileTest, TracksIndependentlyAnnouncedAndAttachedSlots) {
    const auto state = input::gamepad_state_file_t::create(3, runtime);
    ASSERT_NE(state, nullptr);
    const auto initial = read_snapshot(*state);
    EXPECT_EQ(initial.at("version"), 1);
    EXPECT_EQ(initial.at("announced_mask"), 3);
    EXPECT_EQ(initial.at("controllers"), json::array({controller(0, "pending"), controller(1, "pending")}));

    state->attach(0);
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "attached"), controller(1, "pending")}));
    state->attach(1);
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "attached"), controller(1, "attached")}));

    state->remove(1);
    const auto disconnected = read_snapshot(*state);
    EXPECT_EQ(disconnected.at("announced_mask"), 3);
    EXPECT_EQ(disconnected.at("controllers"), json::array({controller(0, "attached")}));
    state->attach(1);
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "attached"), controller(1, "attached")}));
  }

  TEST_F(GamepadStateFileTest, StartsWithOneSlotAndCanAttachAnUnannouncedSlot) {
    const auto state = input::gamepad_state_file_t::create(1, runtime);
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "pending")}));
    state->attach(0);
    state->attach(3);
    state->attach(16);
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "attached"), controller(3, "attached")}));
    state->clear();
    const auto cleared = read_snapshot(*state);
    EXPECT_EQ(cleared.at("announced_mask"), 0);
    EXPECT_EQ(cleared.at("controllers"), json::array());
  }

  TEST_F(GamepadStateFileTest, PublishesWithPrivateOwnershipAndAtomicReplacement) {
    auto state = input::gamepad_state_file_t::create(1, runtime);
    ASSERT_NE(state, nullptr);
    const auto path = state->path();
    EXPECT_EQ(fs::status(path.parent_path()).permissions(), fs::perms::owner_all);
    EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read | fs::perms::owner_write);

    std::ifstream old_file {path};
    state->attach(0);
    EXPECT_EQ(json::parse(old_file).at("controllers"), json::array({controller(0, "pending")}));
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "attached")}));
    state.reset();
    EXPECT_FALSE(fs::exists(path.parent_path()));
  }

  TEST_F(GamepadStateFileTest, DoesNotPublishInSharedOrMissingDirectory) {
    EXPECT_EQ(input::gamepad_state_file_t::create(1, runtime / "missing"), nullptr);
    fs::permissions(runtime, fs::perms::group_read, fs::perm_options::add);
    EXPECT_EQ(input::gamepad_state_file_t::create(1, runtime), nullptr);
  }

  TEST_F(GamepadStateFileTest, DropsStaleSnapshotAndRecoversAfterWriteFailure) {
    const auto state = input::gamepad_state_file_t::create(1, runtime);
    ASSERT_NE(state, nullptr);
    const auto next = state->path().parent_path() / "gamepads.next";
    std::ofstream {next} << "existing file";
    state->attach(0);
    EXPECT_FALSE(fs::exists(state->path()));

    fs::remove(next);
    state->attach(1);
    EXPECT_EQ(read_snapshot(*state).at("controllers"), json::array({controller(0, "attached"), controller(1, "attached")}));
  }
}  // namespace
