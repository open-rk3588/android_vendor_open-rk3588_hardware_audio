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

#include <unistd.h>

#include <algorithm>
#include <set>

#define LOG_TAG "AHAL_AlsaMixerConfig"
#include <Log.h>
#include <android-base/properties.h>

#include <android_hardware_audio_mixer_controls.h>
#include <android_hardware_audio_mixer_controls_enums.h>

#include "MixerConfig.h"

namespace xsd = ::android::hardware::audio::mixer::controls;

namespace aidl::android::hardware::audio::core::alsa {

namespace {

constexpr const char kMixerConfigProperty[] = "persist.vendor.audio.mixer.config";

std::string trim(std::string value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::optional<MixerFunction> toMixerFunction(xsd::Function function) {
    switch (function) {
        case xsd::Function::MASTER_SWITCH:
            return MixerFunction::MASTER_SWITCH;
        case xsd::Function::MASTER_VOLUME:
            return MixerFunction::MASTER_VOLUME;
        case xsd::Function::HW_VOLUME:
            return MixerFunction::HW_VOLUME;
        case xsd::Function::MIC_SWITCH:
            return MixerFunction::MIC_SWITCH;
        case xsd::Function::MIC_GAIN:
            return MixerFunction::MIC_GAIN;
        default:
            return std::nullopt;
    }
}

std::optional<enum mixer_ctl_type> toMixerCtlType(xsd::ControlType type) {
    switch (type) {
        case xsd::ControlType::_bool:
            return MIXER_CTL_TYPE_BOOL;
        case xsd::ControlType::_int:
            return MIXER_CTL_TYPE_INT;
        case xsd::ControlType::_enum:
            return MIXER_CTL_TYPE_ENUM;
        default:
            return std::nullopt;
    }
}

using FunctionControl = std::pair<MixerFunction, MixerControlSpec>;

void appendControls(const std::vector<xsd::Control>& controls,
                    std::vector<FunctionControl>* result) {
    for (const auto& control : controls) {
        const auto function = toMixerFunction(control.getFunction());
        if (!function.has_value()) {
            LOG(WARNING) << __func__ << ": ignoring control with unknown function, value="
                         << static_cast<int>(control.getFunction());
            continue;
        }
        std::optional<enum mixer_ctl_type> type;
        if (control.hasType()) {
            type = toMixerCtlType(control.getType());
            if (!type.has_value()) {
                LOG(WARNING) << __func__ << ": ignoring unknown control type, value="
                             << static_cast<int>(control.getType());
            }
        }
        for (const auto& rawName : control.getName()) {
            std::string name = trim(rawName);
            if (name.empty()) continue;
            result->emplace_back(*function, MixerControlSpec{std::move(name), type});
        }
    }
}

void appendInit(const std::vector<xsd::Init>& initSections, std::vector<MixerInitValue>* result) {
    for (const auto& section : initSections) {
        for (const auto& set : section.getSet()) {
            const std::string name = trim(set.getName());
            const std::string value = trim(set.getValue());
            if (name.empty() || value.empty()) {
                LOG(WARNING) << __func__ << ": ignoring incomplete <set> element";
                continue;
            }
            result->push_back({name, value});
        }
    }
}

}  // namespace

std::ostream& operator<<(std::ostream& os, MixerFunction function) {
    switch (function) {
        case MixerFunction::MASTER_SWITCH:
            os << "master mute";
            break;
        case MixerFunction::MASTER_VOLUME:
            os << "master volume";
            break;
        case MixerFunction::HW_VOLUME:
            os << "volume";
            break;
        case MixerFunction::MIC_SWITCH:
            os << "mic mute";
            break;
        case MixerFunction::MIC_GAIN:
            os << "mic gain";
            break;
    }
    return os;
}

// static
MixerCardConfig MixerConfig::getDefaultCardConfig() {
    return MixerCardConfig{
            .controls =
                    {
                            {MixerFunction::MASTER_SWITCH,
                             {{"Master Playback Switch", MIXER_CTL_TYPE_BOOL}}},
                            {MixerFunction::MASTER_VOLUME,
                             {{"Master Playback Volume", MIXER_CTL_TYPE_INT}}},
                            {MixerFunction::HW_VOLUME,
                             {{"Headphone Playback Volume", MIXER_CTL_TYPE_INT},
                              {"Headset Playback Volume", MIXER_CTL_TYPE_INT},
                              {"PCM Playback Volume", MIXER_CTL_TYPE_INT}}},
                            {MixerFunction::MIC_SWITCH, {{"Capture Switch", MIXER_CTL_TYPE_BOOL}}},
                            {MixerFunction::MIC_GAIN, {{"Capture Volume", MIXER_CTL_TYPE_INT}}},
                    },
            .init = {},
    };
}

// static
std::vector<std::string> MixerConfig::getCandidatePaths() {
    std::vector<std::string> paths;
    const std::string configured =
            ::android::base::GetProperty(kMixerConfigProperty, /*default_value=*/"");
    if (!configured.empty()) {
        paths.push_back(configured);
    }
    for (const char* path : {"/odm/etc/mixers_controls.xml", "/vendor/etc/mixers_controls.xml",
                             "/vendor/etc/mixer_controls.xml", "/system/etc/mixers_controls.xml"}) {
        if (std::find(paths.begin(), paths.end(), path) == paths.end()) {
            paths.emplace_back(path);
        }
    }
    return paths;
}

MixerConfig::MixerConfig() {
    for (const auto& path : getCandidatePaths()) {
        if (access(path.c_str(), R_OK) != 0) continue;
        auto config = xsd::read(path.c_str());
        if (!config.has_value()) {
            LOG(ERROR) << __func__ << ": failed to parse mixer controls config \"" << path << "\"";
            continue;
        }
        appendControls(config->getControl(), &mRootControls);
        appendInit(config->getInit(), &mRootInit);
        for (const auto& card : config->getCard()) {
            const auto index = card.getIndex();
            appendControls(card.getControl(), &mCardControls[index]);
            appendInit(card.getInit(), &mCardInit[index]);
        }
        mPath = path;
        LOG(INFO) << __func__ << ": loaded " << path << ", root controls=" << mRootControls.size()
                  << ", card sections=" << mCardControls.size()
                  << ", root init values=" << mRootInit.size();
        break;
    }
    if (mPath.empty()) {
        LOG(INFO) << __func__ << ": no mixer controls config found, using built-in defaults";
    }
}

// static
const MixerConfig& MixerConfig::getInstance() {
    static const MixerConfig instance;
    return instance;
}

MixerCardConfig MixerConfig::getCardConfig(int card) const {
    MixerCardConfig result = getDefaultCardConfig();

    auto applyControls = [&result](const std::vector<FunctionControl>& entries) {
        std::set<MixerFunction> replaced;
        for (const auto& [function, spec] : entries) {
            // A function explicitly described by the config replaces the
            // built-in list for that function.
            if (replaced.insert(function).second) {
                result.controls[function].clear();
            }
            result.controls[function].push_back(spec);
        }
    };
    auto applyInit = [&result](const std::vector<MixerInitValue>& entries) {
        result.init.insert(result.init.end(), entries.begin(), entries.end());
    };

    applyControls(mRootControls);
    applyInit(mRootInit);

    const auto cardKey = static_cast<unsigned int>(card);
    if (auto it = mCardControls.find(cardKey); it != mCardControls.end()) {
        applyControls(it->second);
    }
    if (auto it = mCardInit.find(cardKey); it != mCardInit.end()) {
        applyInit(it->second);
    }
    return result;
}

}  // namespace aidl::android::hardware::audio::core::alsa
