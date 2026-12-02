#pragma once
#include "planner.h"
#include <optional>

namespace lite::orders {
// The UI implementation verifies the current game screen before an action and
// the resulting game state before it returns. Tests can exercise planning and
// queue accounting without sending input to a real game.
class Workshop {
  public:
    virtual ~Workshop() = default;
    virtual void board() = 0;
    virtual std::vector<Card> scan() = 0;
    virtual bool submit(const Card&) = 0;
    virtual Detail openItem(const Card&, int slot) = 0;
    virtual Detail inspectIngredient(const Ingredient&) = 0;
    virtual void closeDetail() = 0;
    virtual void enterBuilding(const std::wstring& item, const std::wstring& building) = 0;
    virtual void openRoute(const Route&) = 0;
    virtual void backToParent(const std::vector<Hop>& parent) = 0;
    virtual std::vector<Ingredient> unitIngredients() = 0;
    virtual bool inWorkshop(const Hop&) = 0;
    virtual std::optional<int> workshopStock() = 0;
    virtual std::vector<QueueSlot> queue() = 0;
    virtual std::pair<int, int> collect(const QueueSlot&) = 0;
    virtual int startBatch(Quantity quantity, const Inputs& inputs) = 0;
    virtual void sleep(unsigned milliseconds) = 0;
    virtual void progress(std::wstring message) = 0;
    virtual void checkpoint() {}
};

class Workflow {
  public:
    explicit Workflow(Workshop& workshop) : ui_(workshop) {}
    std::size_t run(bool submitNormal);
    unsigned submitted() const { return submitted_; }

  private:
    Workshop& ui_;
    unsigned submitted_{};
    void submit(const std::vector<Card>& cards);
};
} // namespace lite::orders
