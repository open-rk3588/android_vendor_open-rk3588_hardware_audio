/*
 * Copyright (C) 2023 The Android Open Source Project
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

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

#define LOG_TAG "AHAL_AlsaMixer"
#include <Log.h>
#include <android/binder_status.h>
#include <error/expected_utils.h>

#include "Mixer.h"

namespace ndk {

// This enables use of 'error/expected_utils' for ScopedAStatus.

inline bool errorIsOk(const ScopedAStatus& s) {
    return s.isOk();
}

inline std::string errorToString(const ScopedAStatus& s) {
    return s.getDescription();
}

}  // namespace ndk

namespace aidl::android::hardware::audio::core::alsa {

namespace {

std::string trim(const std::string& value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

}  // namespace

// static
Mixer::Controls Mixer::initializeMixerControls(struct mixer* mixer, int card) {
    if (mixer == nullptr) return {};
    const auto config = MixerConfig::getInstance().getCardConfig(card);
    Controls mixerControls;
    for (const auto& [function, specs] : config.controls) {
        std::string matchedNames;
        for (const auto& spec : specs) {
            struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, spec.name.c_str());
            if (ctl == nullptr) continue;
            if (spec.type.has_value() && mixer_ctl_get_type(ctl) != *spec.type) {
                LOG(DEBUG) << __func__ << ": control \"" << spec.name << "\" has type "
                           << mixer_ctl_get_type_string(ctl) << ", expected "
                           << static_cast<int>(*spec.type);
                continue;
            }
            mixerControls[function].push_back(ctl);
            if (!matchedNames.empty()) matchedNames += ",";
            matchedNames += spec.name;
        }
        if (!matchedNames.empty()) {
            LOG(DEBUG) << __func__ << ": card " << card << " " << function << " -> "
                       << matchedNames;
        }
    }
    return mixerControls;
}

// static
void Mixer::applyInitControls(struct mixer* mixer, int card) {
    if (mixer == nullptr) return;
    const auto config = MixerConfig::getInstance().getCardConfig(card);
    for (const auto& initValue : config.init) {
        struct mixer_ctl* ctl = mixer_get_ctl_by_name(mixer, initValue.name.c_str());
        if (ctl == nullptr) {
            LOG(DEBUG) << __func__ << ": control \"" << initValue.name << "\" not found";
            continue;
        }
        const enum mixer_ctl_type type = mixer_ctl_get_type(ctl);
        const unsigned int numValues = mixer_ctl_get_num_values(ctl);
        if (type == MIXER_CTL_TYPE_ENUM) {
            if (mixer_ctl_set_enum_by_string(ctl, initValue.value.c_str()) == 0) {
                LOG(DEBUG) << __func__ << ": set enum \"" << initValue.name << "\" = "
                           << initValue.value;
                continue;
            }
            char* end = nullptr;
            const long value = std::strtol(initValue.value.c_str(), &end, 10);
            if (end != nullptr && *end == '\0' &&
                mixer_ctl_set_value(ctl, 0, static_cast<int>(value)) == 0) {
                LOG(DEBUG) << __func__ << ": set enum \"" << initValue.name << "\" = " << value;
            } else {
                LOG(WARNING) << __func__ << ": failed to set enum \"" << initValue.name << "\" = "
                             << initValue.value;
            }
            continue;
        }
        if (type != MIXER_CTL_TYPE_BOOL && type != MIXER_CTL_TYPE_INT &&
            type != MIXER_CTL_TYPE_INT64 && type != MIXER_CTL_TYPE_BYTE &&
            type != MIXER_CTL_TYPE_IEC958) {
            LOG(DEBUG) << __func__ << ": unsupported control type for \"" << initValue.name << "\"";
            continue;
        }
        size_t pos = 0;
        unsigned int id = 0;
        while (id < numValues) {
            const size_t comma = initValue.value.find(',', pos);
            const std::string token = trim(initValue.value.substr(
                    pos, comma == std::string::npos ? std::string::npos : comma - pos));
            if (token.empty()) break;
            char* end = nullptr;
            const long value = std::strtol(token.c_str(), &end, 10);
            if (end == token.c_str() || *end != '\0') {
                LOG(WARNING) << __func__ << ": invalid value \"" << token << "\" for \""
                             << initValue.name << "\"";
                break;
            }
            if (mixer_ctl_set_value(ctl, id, static_cast<int>(value)) != 0) {
                LOG(WARNING) << __func__ << ": failed to set \"" << initValue.name << "\"[" << id
                             << "] = " << value;
            }
            ++id;
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        LOG(DEBUG) << __func__ << ": set \"" << initValue.name << "\" = " << initValue.value;
    }
}

Mixer::Mixer(int card)
    : mMixer(mixer_open(card)), mMixerControls(initializeMixerControls(mMixer, card)) {
    if (!isValid()) {
        PLOG(ERROR) << __func__ << ": failed to open mixer for card=" << card;
        return;
    }
    applyInitControls(mMixer, card);
    LOG(INFO) << __func__ << ": opened mixer for card=" << card
              << ", config=" << MixerConfig::getInstance().getPath();
}

Mixer::~Mixer() {
    if (isValid()) {
        std::lock_guard l(mMixerAccess);
        mixer_close(mMixer);
    }
}

ndk::ScopedAStatus Mixer::getMasterMute(bool* muted) {
    return getMixerControlMute(MixerFunction::MASTER_SWITCH, muted);
}

ndk::ScopedAStatus Mixer::getMasterVolume(float* volume) {
    return getMixerControlVolume(MixerFunction::MASTER_VOLUME, volume);
}

ndk::ScopedAStatus Mixer::getMicGain(float* gain) {
    return getMixerControlVolume(MixerFunction::MIC_GAIN, gain);
}

ndk::ScopedAStatus Mixer::getMicMute(bool* muted) {
    return getMixerControlMute(MixerFunction::MIC_SWITCH, muted);
}

ndk::ScopedAStatus Mixer::getVolumes(std::vector<float>* volumes) {
    const ControlList* ctls;
    RETURN_STATUS_IF_ERROR(findControls(MixerFunction::HW_VOLUME, &ctls));
    std::vector<int> percents;
    std::lock_guard l(mMixerAccess);
    if (int err = getMixerControlPercent(*ctls, &percents); err != 0) {
        LOG(ERROR) << __func__ << ": failed to get volume, err=" << err;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    std::transform(percents.begin(), percents.end(), std::back_inserter(*volumes),
                   [](int percent) -> float { return std::clamp(percent / 100.0f, 0.0f, 1.0f); });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Mixer::setMasterMute(bool muted) {
    return setMixerControlMute(MixerFunction::MASTER_SWITCH, muted);
}

ndk::ScopedAStatus Mixer::setMasterVolume(float volume) {
    return setMixerControlVolume(MixerFunction::MASTER_VOLUME, volume);
}

ndk::ScopedAStatus Mixer::setMicGain(float gain) {
    return setMixerControlVolume(MixerFunction::MIC_GAIN, gain);
}

ndk::ScopedAStatus Mixer::setMicMute(bool muted) {
    return setMixerControlMute(MixerFunction::MIC_SWITCH, muted);
}

ndk::ScopedAStatus Mixer::setVolumes(const std::vector<float>& volumes) {
    const ControlList* ctls;
    RETURN_STATUS_IF_ERROR(findControls(MixerFunction::HW_VOLUME, &ctls));
    std::vector<int> percents;
    std::transform(
            volumes.begin(), volumes.end(), std::back_inserter(percents),
            [](float volume) -> int { return std::floor(std::clamp(volume, 0.0f, 1.0f) * 100); });
    if (percents.empty()) {
        LOG(ERROR) << __func__ << ": empty volume vector";
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    std::lock_guard l(mMixerAccess);
    if (int err = setMixerControlPercent(*ctls, percents); err != 0) {
        LOG(ERROR) << __func__ << ": failed to set volume, err=" << err;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Mixer::findControls(MixerFunction function, const ControlList** result) {
    if (!isValid()) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    if (auto it = mMixerControls.find(function); it != mMixerControls.end() && !it->second.empty()) {
        *result = &it->second;
        return ndk::ScopedAStatus::ok();
    }
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Mixer::getMixerControlMute(MixerFunction function, bool* muted) {
    const ControlList* ctls;
    RETURN_STATUS_IF_ERROR(findControls(function, &ctls));
    std::lock_guard l(mMixerAccess);
    std::vector<int> mutedValues;
    if (int err = getMixerControlValues(*ctls, &mutedValues); err != 0) {
        LOG(ERROR) << __func__ << ": failed to get " << function << ", err=" << err;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    if (mutedValues.empty()) {
        LOG(ERROR) << __func__ << ": got no values for " << function;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    *muted = mutedValues[0] != 0;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Mixer::getMixerControlVolume(MixerFunction function, float* volume) {
    const ControlList* ctls;
    RETURN_STATUS_IF_ERROR(findControls(function, &ctls));
    std::lock_guard l(mMixerAccess);
    std::vector<int> percents;
    if (int err = getMixerControlPercent(*ctls, &percents); err != 0) {
        LOG(ERROR) << __func__ << ": failed to get " << function << ", err=" << err;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    if (percents.empty()) {
        LOG(ERROR) << __func__ << ": got no values for " << function;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    *volume = std::clamp(percents[0] / 100.0f, 0.0f, 1.0f);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Mixer::setMixerControlMute(MixerFunction function, bool muted) {
    const ControlList* ctls;
    RETURN_STATUS_IF_ERROR(findControls(function, &ctls));
    std::lock_guard l(mMixerAccess);
    if (int err = setMixerControlValue(*ctls, muted ? 0 : 1); err != 0) {
        LOG(ERROR) << __func__ << ": failed to set " << function << " to " << muted
                   << ", err=" << err;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Mixer::setMixerControlVolume(MixerFunction function, float volume) {
    const ControlList* ctls;
    RETURN_STATUS_IF_ERROR(findControls(function, &ctls));
    volume = std::clamp(volume, 0.0f, 1.0f);
    std::lock_guard l(mMixerAccess);
    if (int err = setMixerControlPercent(*ctls, std::floor(volume * 100)); err != 0) {
        LOG(ERROR) << __func__ << ": failed to set " << function << " to " << volume
                   << ", err=" << err;
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    return ndk::ScopedAStatus::ok();
}

int Mixer::getMixerControlPercent(const ControlList& ctls, std::vector<int>* percents) {
    struct mixer_ctl* ctl = ctls.front();
    const unsigned int n = mixer_ctl_get_num_values(ctl);
    percents->resize(n);
    for (unsigned int id = 0; id < n; id++) {
        if (int valueOrError = mixer_ctl_get_percent(ctl, id); valueOrError >= 0) {
            (*percents)[id] = valueOrError;
        } else {
            return valueOrError;
        }
    }
    return 0;
}

int Mixer::getMixerControlValues(const ControlList& ctls, std::vector<int>* values) {
    struct mixer_ctl* ctl = ctls.front();
    const unsigned int n = mixer_ctl_get_num_values(ctl);
    values->resize(n);
    for (unsigned int id = 0; id < n; id++) {
        if (int valueOrError = mixer_ctl_get_value(ctl, id); valueOrError >= 0) {
            (*values)[id] = valueOrError;
        } else {
            return valueOrError;
        }
    }
    return 0;
}

int Mixer::setMixerControlPercent(const ControlList& ctls, int percent) {
    for (struct mixer_ctl* ctl : ctls) {
        const unsigned int n = mixer_ctl_get_num_values(ctl);
        for (unsigned int id = 0; id < n; id++) {
            if (int error = mixer_ctl_set_percent(ctl, id, percent); error != 0) {
                return error;
            }
        }
    }
    return 0;
}

int Mixer::setMixerControlPercent(const ControlList& ctls, const std::vector<int>& percents) {
    for (struct mixer_ctl* ctl : ctls) {
        const unsigned int n = mixer_ctl_get_num_values(ctl);
        for (unsigned int id = 0; id < n; id++) {
            const int percent = id < percents.size() ? percents[id] : percents.back();
            if (int error = mixer_ctl_set_percent(ctl, id, percent); error != 0) {
                return error;
            }
        }
    }
    return 0;
}

int Mixer::setMixerControlValue(const ControlList& ctls, int value) {
    for (struct mixer_ctl* ctl : ctls) {
        const unsigned int n = mixer_ctl_get_num_values(ctl);
        for (unsigned int id = 0; id < n; id++) {
            if (int error = mixer_ctl_set_value(ctl, id, value); error != 0) {
                return error;
            }
        }
    }
    return 0;
}

}  // namespace aidl::android::hardware::audio::core::alsa
