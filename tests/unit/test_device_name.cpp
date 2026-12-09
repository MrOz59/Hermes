/**
 * @file tests/unit/test_device_name.cpp
 * @brief Device names survive saving and loading the state file.
 */
#include "../tests_common.h"

#include <src/device_name.h>
#include <string>
#include <vector>

namespace {
  using nvhttp::device_name_deduplicator;
  using nvhttp::without_duplicate_suffix;

  /// The names one save_state() writes for devices with these names.
  std::vector<std::string> saved(const std::vector<std::string> &names) {
    device_name_deduplicator deduplicator;
    std::vector<std::string> out;
    for (const auto &name : names) {
      out.push_back(deduplicator.unique(name));
    }
    return out;
  }
}  // namespace

TEST(DeviceNameTest, KeepsParenthesesThePersonTyped) {
  EXPECT_EQ(saved({"Steam Deck (OLED)"}), (std::vector<std::string> {"Steam Deck (OLED)"}));
  EXPECT_EQ(saved({"Pixel (work)", "Pixel (home)"}), (std::vector<std::string> {"Pixel (work)", "Pixel (home)"}));
  EXPECT_EQ(saved({"Living room (TV) (4K)"}), (std::vector<std::string> {"Living room (TV) (4K)"}));
}

TEST(DeviceNameTest, NumbersRepeatedNames) {
  EXPECT_EQ(saved({"Pixel", "Pixel", "Pixel"}), (std::vector<std::string> {"Pixel", "Pixel (2)", "Pixel (3)"}));
  EXPECT_EQ(saved({"Steam Deck (OLED)", "Steam Deck (OLED)"}), (std::vector<std::string> {"Steam Deck (OLED)", "Steam Deck (OLED) (2)"}));
}

TEST(DeviceNameTest, SavingAgainChangesNothing) {
  for (const std::vector<std::string> &names : {
         std::vector<std::string> {"Pixel", "Pixel", "Steam Deck (OLED)", "Steam Deck (OLED)"},
         std::vector<std::string> {"Pixel (work)", "Pixel (home)", "Pixel"},
         std::vector<std::string> {"TV", "TV (2)", "TV"},
       }) {
    const auto first = saved(names);
    EXPECT_EQ(saved(first), first);
  }
}

TEST(DeviceNameTest, NamesStayDistinct) {
  // A device already called "TV (2)" does not end up sharing its name.
  EXPECT_EQ(saved({"TV", "TV", "TV (2)"}), (std::vector<std::string> {"TV", "TV (2)", "TV (3)"}));
  EXPECT_EQ(saved({"TV (2)", "TV (2)"}), (std::vector<std::string> {"TV (2)", "TV (3)"}));
  // The order the devices come in does not swap names that are already distinct.
  EXPECT_EQ(saved({"TV (2)", "TV"}), (std::vector<std::string> {"TV (2)", "TV"}));
}

TEST(DeviceNameTest, StripsOnlyATrailingNumber) {
  EXPECT_EQ(without_duplicate_suffix("Pixel (2)"), "Pixel");
  EXPECT_EQ(without_duplicate_suffix("Pixel (12)"), "Pixel");
  EXPECT_EQ(without_duplicate_suffix("Steam Deck (OLED) (2)"), "Steam Deck (OLED)");
  EXPECT_EQ(without_duplicate_suffix("Steam Deck (OLED)"), "Steam Deck (OLED)");
  EXPECT_EQ(without_duplicate_suffix("Pixel (2) work"), "Pixel (2) work");
  EXPECT_EQ(without_duplicate_suffix("Pixel ()"), "Pixel ()");
  EXPECT_EQ(without_duplicate_suffix("Pixel(2)"), "Pixel(2)");
  EXPECT_EQ(without_duplicate_suffix("(2)"), "(2)");
  EXPECT_EQ(without_duplicate_suffix(""), "");
}
