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

#pragma once

#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <android-base/thread_annotations.h>
#include <android/binder_auto_utils.h>

extern "C" {
#include <tinyalsa/mixer.h>
}

#include "MixerConfig.h"

namespace aidl::android::hardware::audio::core::alsa {

class Mixer {
  public:
    explicit Mixer(int card);
    ~Mixer();

    bool isValid() const { return mMixer != nullptr; }

    ndk::ScopedAStatus getMasterMute(bool* muted);
    ndk::ScopedAStatus getMasterVolume(float* volume);
    ndk::ScopedAStatus getMicGain(float* gain);
    ndk::ScopedAStatus getMicMute(bool* muted);
    ndk::ScopedAStatus getVolumes(std::vector<float>* volumes);
    ndk::ScopedAStatus setMasterMute(bool muted);
    ndk::ScopedAStatus setMasterVolume(float volume);
    ndk::ScopedAStatus setMicGain(float gain);
    ndk::ScopedAStatus setMicMute(bool muted);
    ndk::ScopedAStatus setVolumes(const std::vector<float>& volumes);

  private:
    using Controls = std::map<MixerFunction, std::vector<struct mixer_ctl*>>;
    using ControlList = std::vector<struct mixer_ctl*>;

    static Controls initializeMixerControls(struct mixer* mixer, int card);
    static void applyInitControls(struct mixer* mixer, int card);

    ndk::ScopedAStatus findControls(MixerFunction function, const ControlList** result);
    ndk::ScopedAStatus getMixerControlMute(MixerFunction function, bool* muted);
    ndk::ScopedAStatus getMixerControlVolume(MixerFunction function, float* volume);
    ndk::ScopedAStatus setMixerControlMute(MixerFunction function, bool muted);
    ndk::ScopedAStatus setMixerControlVolume(MixerFunction function, float volume);

    int getMixerControlPercent(const ControlList& ctls, std::vector<int>* percents)
            REQUIRES(mMixerAccess);
    int getMixerControlValues(const ControlList& ctls, std::vector<int>* values)
            REQUIRES(mMixerAccess);
    int setMixerControlPercent(const ControlList& ctls, int percent) REQUIRES(mMixerAccess);
    int setMixerControlPercent(const ControlList& ctls, const std::vector<int>& percents)
            REQUIRES(mMixerAccess);
    int setMixerControlValue(const ControlList& ctls, int value) REQUIRES(mMixerAccess);

    // Since ALSA functions do not use internal locking, enforce thread safety at our level.
    std::mutex mMixerAccess;
    // The mixer object is owned by ALSA and will be released when the mixer is closed.
    struct mixer* const mMixer;
    // `mMixerControls` will only be initialized in constructor. After that, it will only be
    // read but not be modified. Each mixer_ctl object is owned by ALSA, it's life span is
    // the same as of the mixer itself.
    const Controls mMixerControls;
};

}  // namespace aidl::android::hardware::audio::core::alsa
