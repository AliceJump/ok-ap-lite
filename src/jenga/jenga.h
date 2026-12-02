#pragma once

#include "../vision.h"
#include <memory>
#include <vector>

namespace lite {

struct JengaOptions {
    int inputLeadMs = 45;
};
struct JengaDrop {
    std::uint64_t atMs{}, deadlineMs{};
};
enum class JengaEvent {
    none,
    started,
    released,
    perfect,
    good,
    miss,
    unconfirmed,
    reacquiring,
    stopped,
    unavailable
};
struct JengaSession;

class JengaState {
  public:
    JengaState() = default;
    ~JengaState();
    JengaState(const JengaState&) = delete;
    JengaState& operator=(const JengaState&) = delete;
    JengaState(JengaState&&) noexcept;
    JengaState& operator=(JengaState&&) noexcept;
    bool active() const { return bool(session_); }
    JengaEvent event{};

  private:
    friend std::optional<JengaDrop> jengaStep(Reader&, JengaState&, std::uint64_t, const JengaOptions&);
    friend bool jengaDropValid(const JengaState&, std::uint64_t);
    friend std::optional<JengaDrop> pollJengaDrop(JengaState&,std::uint64_t);
    friend void jengaDropPosted(JengaState&, std::uint64_t);
    friend void jengaDropCancelled(JengaState&);
    void stop();
    std::shared_ptr<JengaSession> session_;
    std::vector<std::uint32_t> stalled_;
    std::uint64_t retryAt_{};
};

// Caller owns foreground checks and F key-up, including cancellation on detach.
// Poll active sessions at <=10ms; heavy image matching runs off the UI thread.
std::optional<JengaDrop> jengaStep(Reader& reader, JengaState& state, std::uint64_t nowMs,
                                   const JengaOptions& options = {});
bool jengaDropValid(const JengaState& state, std::uint64_t nowMs);
std::optional<JengaDrop> pollJengaDrop(JengaState& state,std::uint64_t nowMs);
void jengaDropPosted(JengaState& state, std::uint64_t nowMs);
void jengaDropCancelled(JengaState& state);

} // namespace lite
