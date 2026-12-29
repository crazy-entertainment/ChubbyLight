#include "host_options.h"
#include "encoder_choice.h"
#include <algorithm>
#include <array>
#include <vector>

namespace chubby {
  namespace {
    struct Choice {
      const char *value, *config;
    };
    struct Setting {
      const char *name;
      std::vector<Choice> choices;
    };
    // Only these fixed lines reach the engine. The first choice of each setting is its default.
    const std::array settings = {
      Setting{"encoder", {{"auto", ""}, {"nvenc", "encoder = nvenc\n"}, {"quicksync", "encoder = quicksync\n"},
                          {"amdvce", "encoder = amdvce\n"}, {"software", "encoder = software\n"}}},
      Setting{"priority", {{"latency", ""},
        {"balanced", "nvenc_preset = 4\nqsv_preset = slow\namd_usage = lowlatency\nsw_preset = veryfast\n"},
        {"quality", "nvenc_preset = 6\nqsv_preset = slower\namd_usage = lowlatency_high_quality\n"
                    "amd_quality = quality\nsw_preset = faster\n"}}},
      Setting{"formats", {{"all", ""}, {"hevc", "av1_mode = 1\n"}, {"h264", "av1_mode = 1\nhevc_mode = 1\n"}}},
      Setting{"hdr", {{"auto", ""}, {"off", ""}}},
      Setting{"sound", {{"on", ""}, {"off", "stream_audio = disabled\n"}}},
      // Sunshine doesn't know these, host/encoder.cpp reads them. They are explained in client/ui/Home.qml.
      Setting{"render", {{"off", ""}, {"on", "render = 1\n"}}},
    };
    // Any whole number in its range, as text. The usual ones are those of EncoderLimits in core/encoder_choice.h.
    struct Number {
      const char *name, *config;
      int usual, least, most;
    };
    constexpr EncoderLimits defaults{};
    constexpr Number numbers[] = {
      {"renderWait","render_wait",defaults.wait,1,600}, {"renderCalm","render_calm",defaults.calm,1,600},
      {"renderUse","render_use",defaults.others,1,100}, {"renderShare","render_share",defaults.late,1,100},
      {"renderLate","render_late",15,1,500}
    };
  }

  Json read_host_options(const Json &options) {
    require(options.is_object());
    Json result = Json::object();
    for (const auto &setting : settings) {
      const auto value = options.value(setting.name, std::string(setting.choices.front().value));
      require(std::ranges::any_of(setting.choices, [&](const Choice &choice) { return value == choice.value; }));
      result[setting.name] = value;
    }
    for (const auto &number : numbers) {
      const auto value = options.value(number.name, std::to_string(number.usual));
      require(!value.empty() && value.size() <= 3 && value.find_first_not_of("0123456789") == value.npos);
      const int given = std::stoi(value);
      require(given >= number.least && given <= number.most);
      result[number.name] = std::to_string(given);
    }
    for (const auto &[name, value] : options.items()) require(result.contains(name));
    return result;
  }

  std::string host_config(const Json &options) {
    std::string text;
    for (const auto &setting : settings)
      for (const auto &choice : setting.choices)
        if (options.at(setting.name) == choice.value) text += choice.config;
    // Sunshine: 1 withholds the codec, 2 advertises SDR only for an allowed codec.
    if (options.at("hdr") == "off") {
      if (options.at("formats") == "all") text += "av1_mode = 2\n";
      if (options.at("formats") != "h264") text += "hevc_mode = 2\n";
    }
    if (options.at("render") == "on")
      for (const auto &number : numbers) text += std::string(number.config) + " = " + options.at(number.name).get<std::string>() + "\n";
    return text;
  }
}
