#pragma once

#include "common.hpp"

#include <functional>
#include <memory>

namespace winlite {

// CoreAudio master volume & mute service with instant callback notifications
// (hardware media keys, Windows volume mixer, taskbar slider, etc.).
class AudioService {
public:
    using ChangeCallback = std::function<void(const AudioInfo&, bool showOsd)>;

    AudioService();
    ~AudioService();

    AudioService(const AudioService&) = delete;
    AudioService& operator=(const AudioService&) = delete;

    // Call on a COM-initialized thread (STA or MTA; calls CoInitializeEx internally if needed).
    bool init(ChangeCallback onChange = {});
    void shutdown();

    void refresh();

    // Thread-safe snapshot
    AudioInfo getInfo() const;

    // Volume controls (range 0.0f .. 1.0f)
    bool setVolume(float level01);
    bool adjustVolume(float delta);
    bool toggleMute();
    bool setMute(bool muted);

    // Useful if default output device switches (e.g., headphones plugged in)
    bool rebindDefaultDevice();

    // Safely hides Windows 10's native NativeHWNDHost volume flyout if visible.
    static void hideNativeVolumeFlyout();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite
