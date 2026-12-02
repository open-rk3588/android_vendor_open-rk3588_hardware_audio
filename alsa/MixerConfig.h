/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

extern "C" {
#include <tinyalsa/mixer.h>
}

namespace aidl::android::hardware::audio::core::alsa {

// Control functions exposed to the Android audio framework.
enum class MixerFunction {
    MASTER_SWITCH,
    MASTER_VOLUME,
    HW_VOLUME,
    MIC_SWITCH,
    MIC_GAIN,
};

std::ostream& operator<<(std::ostream&, MixerFunction);

struct MixerControlSpec {
    std::string name;
    // When set, the control is only used if its type matches.
    std::optional<enum mixer_ctl_type> type;
};

struct MixerInitValue {
    std::string name;
    std::string value;
};

// Effective configuration for one ALSA card.
struct MixerCardConfig {
    std::map<MixerFunction, std::vector<MixerControlSpec>> controls;
    std::vector<MixerInitValue> init;
};

// Parsed /vendor/etc/mixers_controls.xml (or the legacy mixer_controls.xml).
// The file is optional: built-in defaults are used when it is absent.
class MixerConfig {
  public:
    static const MixerConfig& getInstance();

    // Returns the built-in defaults merged with the root-level section and,
    // when present, the <card index="..."> section for this card.
    MixerCardConfig getCardConfig(int card) const;

    const std::string& getPath() const { return mPath; }
    bool isLoaded() const { return !mPath.empty(); }

  private:
    using FunctionControl = std::pair<MixerFunction, MixerControlSpec>;

    MixerConfig();

    static MixerCardConfig getDefaultCardConfig();
    static std::vector<std::string> getCandidatePaths();

    // Root-level entries, and per-card entries merged on top of them.
    std::vector<FunctionControl> mRootControls;
    std::vector<MixerInitValue> mRootInit;
    std::map<unsigned int, std::vector<FunctionControl>> mCardControls;
    std::map<unsigned int, std::vector<MixerInitValue>> mCardInit;
    std::string mPath;
};

}  // namespace aidl::android::hardware::audio::core::alsa
