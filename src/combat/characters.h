#pragma once
#include "hud.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lite::combat {
enum class Character {
    base,
    abby,
    anais,
    cathbelle,
    faridah,
    hanYouyou,
    katalua,
    lanXiangzi,
    lily,
    luruka,
    maple,
    metsa,
    minamotoChiyo,
    mitty,
    morwyn,
    nono,
    peipei,
    pengpeng,
    ruby,
    shalle,
    starborn,
    symphoria,
    terara,
    xiaoyu
};
struct CharacterSpec {
    Character character;
    const char* name;
    const wchar_t* display;
};
extern const std::array<CharacterSpec, 24> characters;
Character characterByName(const std::string& name);
struct Portrait {
    std::array<std::uint32_t, 56 * 56> pixels{};
};
struct Template {
    std::string id;                // canonical UUID used by upstream bindings.json
    std::string binding;           // may refer to a retired upstream character
    std::optional<Portrait> image; // missing PNGs remain editable in the library
};
struct Match {
    int index = -1;
    Character character = Character::base;
    double similarity{};
};
using Team = std::array<Match, 3>;
struct RecentSlot {
    std::string id;
    std::optional<Portrait> image;
    double similarity{};
};
using RecentTeam = std::array<RecentSlot, 3>;
double portraitScore(const Portrait& portrait, const Portrait& reference);
std::filesystem::path defaultCharacterDirectory();
class CharacterLibrary {
  public:
    explicit CharacterLibrary(std::filesystem::path directory = defaultCharacterDirectory());
    // An empty path is unavailable. A directory without bindings is an empty library.
    bool reload();
    void unload(); // discard decoded images when the feature closes
    bool bind(const std::string& id, Character choice);
    bool erase(const std::string& id);
    // Capture is explicit; ordinary combat recognition never saves new portraits.
    bool capture(Reader& reader, Team& team);
    Team observe(Reader& reader);
    const RecentTeam* recent() const { return recent_.get(); }
    const std::vector<Template>& entries() const { return entries_; }

  private:
    std::filesystem::path directory_;
    std::vector<Template> entries_;
    std::unique_ptr<RecentTeam> recent_;
    bool loaded_{};
    bool saveIndex(const std::vector<Template>& entries);
    Match match(const Portrait& portrait) const;
};
} // namespace lite::combat
