#pragma once
#include "channel.h"
#include "workflow.h"
#include <type_traits>

namespace lite::orders {
class Screen final : public Workshop {
  public:
    explicit Screen(Channel& channel) : io_(channel), epoch_(channel.epoch()) {}
    void restart() {
        epoch_ = io_.epoch();
        confirming_ = false;
    }
    void board() override;
    std::vector<Card> scan() override;
    bool submit(const Card&) override;
    Detail openItem(const Card&, int slot) override;
    Detail inspectIngredient(const Ingredient&) override;
    void closeDetail() override;
    void enterBuilding(const std::wstring&, const std::wstring&) override;
    void openRoute(const Route&) override;
    void backToParent(const std::vector<Hop>&) override;
    std::vector<Ingredient> unitIngredients() override;
    bool inWorkshop(const Hop&) override;
    std::optional<int> workshopStock() override;
    std::vector<QueueSlot> queue() override;
    std::pair<int, int> collect(const QueueSlot&) override;
    int startBatch(Quantity, const Inputs&) override;
    void sleep(unsigned ms) override;
    void progress(std::wstring message) override { io_.progress(std::move(message)); }
    void checkpoint() override { io_.checkpoint(epoch_); }

  private:
    Channel& io_;
    std::uint64_t epoch_;
    bool confirming_{};
    std::optional<std::pair<std::wstring, std::wstring>> expectedWorkshop_;
    bool currentWorkshop(const Observation&) const;

    template <class F> auto read(F inspect) {
        using T = std::decay_t<decltype(inspect(std::declval<const Observation&>()))>;
        std::optional<T> result;
        io_.exchange(
            [&](Observation& view, daily::Frame&, daily::Navigation&, bool&) {
                result.emplace(inspect(view));
                return daily::Tick{daily::Status::running, {}, 1};
            },
            epoch_, confirming_);
        return std::move(*result);
    }
    template <class F> bool act(F verify) {
        bool offered = false;
        io_.exchange(
            [&](Observation& view, daily::Frame&, daily::Navigation&, bool&) {
                const daily::Action action = verify(view);
                offered = action.kind != daily::Action::Kind::none;
                return daily::Tick{daily::Status::running, action, 1};
            },
            epoch_, false);
        return offered;
    }
    template <class F> void wait(const std::wstring& label, F predicate, unsigned limit = 5000) {
        const auto start = io_.now();
        do {
            if (read(predicate))
                return;
            sleep(100);
        } while (io_.now() - start < limit);
        throw ReadError{L"等待" + label + L"超时"};
    }
    template <class F> auto confirmation(F check) -> decltype(check()) {
        struct End {
            bool& flag;
            ~End() { flag = false; }
        } end{confirming_};
        confirming_ = true;
        try {
            return check();
        } catch (const ReadError& error) {
            throw Unconfirmed{error.message};
        }
    }
    using BoardVisitor = std::function<bool(const std::vector<Card>&, std::optional<int>)>;
    void visitBoard(const BoardVisitor&, bool countFirst);
    Card locate(const Card&);
    void readSources(const std::function<bool(const std::vector<SourceRow>&)>& visitor);
    Detail detail();
    Detail inspect(const Ingredient&);
    void openCard(const Card&);
    static Point point(double x, double y);
};
} // namespace lite::orders
