#pragma once
#include "home.h"
#include "navigation.h"
#include "options.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lite::daily {

enum class MillSlot { idle, busy, ready };

enum class MillKey {
    working,
    ready,
    crafted,
    queueIdle,
    salt,
    wheatFlour,
    moonPotato,
    wolfPepper,
    tomatoSauce,
    cornFlour,
    pieFlour
};

struct MillAmount {
    double owned{};
    int required{};
};

// Pure helpers exported for deterministic unit testing.
std::optional<MillAmount> parseMillAmounts(std::wstring_view text, std::optional<int> unitCost = std::nullopt);
bool matchesMillKey(MillKey key, std::wstring_view text, bool suffix = false);
std::vector<TextHit> joinMillWords(std::vector<TextHit> words);

class HomeMill {
  public:
    Tick step(Frame& frame, Navigation& nav, const HomeMillOptions& options, std::uint64_t now);
    void acknowledge(bool sent);
    void missingFrame() { home_.missingFrame(); }
    void reset() { *this = {}; }
    int totalStarted() const { return totalStarted_; }
    static bool inMill(Frame& frame);

  private:
    enum class Phase {
        init,
        initClosePicker,
        initLeaveMill,
        initEnsureBuildings,
        claimHome,
        goHome,
        openBuildings,
        ensureBuildings,
        scanGrid,
        openMill,
        scrollGrid,
        scrollCheck,
        collectWait,
        postCollectWait,
        findRecipe,
        selectRecipe,
        tapMin,
        readUnit,
        openPicker,
        readPicker,
        waitSlotSelected,
        confirmPicker,
        closePickerSkip,
        verifyUnit,
        tapMax,
        verifyBatch,
        waitStart,
        waitNextRound,
        exitMill,
        exitEnsureBuildings,
        leaveMain,
        done
    };

    using Queue = std::array<MillSlot, 4>;

    static bool inPicker(Frame& frame);
    static bool isDetail(Frame& frame);
    static bool slotSelected(Frame& frame, Point pt);
    static std::optional<double> cardLevel(Frame& frame, const Rect& box);
    static bool cardDimmed(Frame& frame, const Rect& box, const std::vector<TextHit>& words, bool relativeDim);
    static std::vector<TextHit> readWords(Frame& frame, Rect box, bool enlarge);
    static std::optional<Queue> readQueue(Frame& frame, bool enlarge);
    static std::optional<int> readQuantity(Frame& frame, bool enlarge);
    static std::optional<MillAmount> readIngredientAmounts(Frame& frame, bool enlarge);
    static bool detailMatches(Frame& frame, MillKey key);
    static bool batchMatches(Frame& frame, int unitCost, bool useMax, bool enlarge);

    std::vector<MillKey> enabledProducts(const HomeMillOptions& opt) const;
    Tick failAndLeave(Frame& frame, Navigation& nav, std::uint64_t now, const wchar_t* reason);

    Phase phase_{Phase::init};
    Home home_;
    std::uint64_t next_{}, deadline_{}, roundWaitUntil_{};
    int scrolls_{}, totalStarted_{}, productOffset_{};
    int produceStep_{}, freeSlots_{}, roundStarted_{}, selectAttempt_{};
    int currentUnitCost_{};
    bool millFound_{}, enlarge_{}, awaitingAck_{}, clickFailed_{};
    bool initialQueueValid_{};
    Queue initialQueue_{}, afterQueue_{};
    int expectedIdleMin_{-1}, expectedIdleExact_{-1};
    MillKey activeProduct_{MillKey::salt};
    Point millStation_{}, recipeCenter_{}, chosenSlot_{};
    std::optional<std::uint64_t> beforeScrollHash_;
    std::wstring statusBuf_;
};

} // namespace lite::daily
