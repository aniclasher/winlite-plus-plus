#pragma once

#include "common.hpp"

#include <functional>
#include <memory>
#include <string>

namespace winlite {

// Media transport interface (WinRT SMTC via raw COM vtables with VK_MEDIA_* &
// common player window title fallback — zero crash risk on Win10 19044).
class IMediaProvider {
public:
    virtual ~IMediaProvider() = default;
    virtual bool init() = 0;
    virtual void shutdown() = 0;
    virtual MediaInfo getInfo() const = 0;
    virtual bool playPause() = 0;
    virtual bool next() = 0;
    virtual bool prev() = 0;
    virtual bool seek(double seconds) = 0;
};

class MediaService : public IMediaProvider {
public:
    using ChangeCallback = std::function<void(const MediaInfo&)>;

    MediaService();
    ~MediaService() override;

    MediaService(const MediaService&) = delete;
    MediaService& operator=(const MediaService&) = delete;

    bool init() override;
    void setChangeCallback(ChangeCallback cb);
    void shutdown() override;

    // Refresh now (also runs automatically on background worker thread).
    void refresh();

    MediaInfo getInfo() const override;
    bool playPause() override;
    bool next() override;
    bool prev() override;
    bool seek(double seconds) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Async WinHTTP weather fetcher (wttr.in JSON API with 30-min cache in
// %USERPROFILE%\.config\winlite-pp\weather.json). Non-blocking, offline-safe.
class WeatherService {
public:
    using ChangeCallback = std::function<void(const WeatherInfo&)>;

    WeatherService();
    ~WeatherService();

    WeatherService(const WeatherService&) = delete;
    WeatherService& operator=(const WeatherService&) = delete;

    void start(const std::wstring& city = L"", ChangeCallback onChange = {});
    void stop();

    void setCity(const std::wstring& city);
    void refreshNow(); // triggers async fetch

    WeatherInfo getInfo() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite
