#pragma once
#include "launcher.h"
#include <memory>
#include <optional>
#include <vector>

namespace lite::device {
class AudioSession {
public:
    virtual ~AudioSession() = default;
    virtual DWORD process() const = 0;
    virtual const std::wstring& identity() const = 0;
    virtual std::optional<bool> muted() const = 0;
    virtual bool mute(bool value) = 0;
};
class SessionMixer {
public:
    virtual ~SessionMixer() = default;
    virtual std::vector<std::shared_ptr<AudioSession>> sessions(DWORD process) = 0;
};
// Restore only sessions this helper actually muted. A user's pre-existing mute stays intact.
class BackgroundAudio {
public:
    BackgroundAudio() = default;
    explicit BackgroundAudio(SessionMixer& mixer) : mixer_(&mixer) {}
    ~BackgroundAudio();
    void background(DWORD process);
    void restore();
private:
    SessionMixer* mixer_{};
    std::unique_ptr<SessionMixer> ownedMixer_;
    std::vector<std::shared_ptr<AudioSession>> changed_;
    DWORD process_{};
};
} // namespace lite::device
