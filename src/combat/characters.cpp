#include "characters.h"
#include "image_util.h"

namespace lite::combat {
const std::array<CharacterSpec, 24> characters{{{Character::base, "BaseChar", L"默认"},
                                                {Character::abby, "Abby", L"阿比"},
                                                {Character::anais, "Anais", L"艾妮丝"},
                                                {Character::cathbelle, "Cathbelle", L"姬瑟贝露"},
                                                {Character::faridah, "Faridah", L"法兰塔"},
                                                {Character::hanYouyou, "HanYouyou", L"寒悠悠"},
                                                {Character::katalua, "Katalua", L"卡塔露"},
                                                {Character::lanXiangzi, "LanXiangzi", L"兰香子"},
                                                {Character::lily, "Lily", L"莉莉"},
                                                {Character::luruka, "Luruka", L"璐璐卡"},
                                                {Character::maple, "Maple", L"枫糖"},
                                                {Character::metsa, "Metsa", L"米砂"},
                                                {Character::minamotoChiyo, "MinamotoChiyo", L"源千代"},
                                                {Character::mitty, "Mitty", L"米蒂"},
                                                {Character::morwyn, "Morwyn", L"末音"},
                                                {Character::nono, "Nono", L"诺诺"},
                                                {Character::peipei, "Peipei", L"佩佩"},
                                                {Character::pengpeng, "Pengpeng", L"芃芃"},
                                                {Character::ruby, "Ruby", L"红宝石"},
                                                {Character::shalle, "Shalle", L"夏儿"},
                                                {Character::starborn, "Starborn", L"星临者"},
                                                {Character::symphoria, "Symphoria", L"西芙莉雅"},
                                                {Character::terara, "Terara", L"忒拉拉"},
                                                {Character::xiaoyu, "TushanXiaoyu", L"涂山小玉"}}};
Character characterByName(const std::string& name) {
    for (const auto& c : characters)
        if (c.name == name)
            return c.character;
    return Character::base;
}
namespace {
using namespace image;
using Channels = std::array<unsigned char, 3>;
using Blurred = std::array<Channels, 56 * 56>;
int reflect(int offset) { return offset < 0 ? -offset : offset >= 56 ? 110 - offset : offset; }
Blurred smooth(const Portrait& img) {
    static const auto weights = [] {
        std::array<double, 9> a{};
        double sum = 0;
        for (int i = -4; i <= 4; ++i) {
            a[i + 4] = std::exp(-i * i / (2. * 1.1 * 1.1));
            sum += a[i + 4];
        }
        for (auto& k : a)
            k /= sum;
        return a;
    }();
    std::array<std::array<float, 3>, 56 * 56> horizontal{};
    for (int y = 0; y < 56; ++y)
        for (int x = 0; x < 56; ++x) {
            auto& sum = horizontal[y * 56 + x];
            for (int dx = -4; dx <= 4; ++dx) {
                const auto p = img.pixels[y * 56 + reflect(x + dx)];
                for (int c = 0; c < 3; ++c)
                    sum[c] += static_cast<float>(((p >> (8 * c)) & 255) * weights[dx + 4]);
            }
        }
    Blurred result{};
    for (int y = 0; y < 56; ++y)
        for (int x = 0; x < 56; ++x)
            for (int c = 0; c < 3; ++c) {
                double value = 0;
                for (int dy = -4; dy <= 4; ++dy)
                    value += weights[dy + 4] * horizontal[reflect(y + dy) * 56 + x][c];
                result[y * 56 + x][c] = static_cast<unsigned char>(nearest(value));
            }
    return result;
}
} // namespace
double portraitScore(const Portrait& portrait, const Portrait& reference) {
    const auto target = smooth(reference);
    constexpr int side = 42, n = side * side;
    std::array<double, 3> mean{}, squared{};
    for (int y = 7; y < 49; ++y)
        for (int x = 7; x < 49; ++x)
            for (int c = 0; c < 3; ++c) {
                const auto v = target[y * 56 + x][c];
                mean[c] += v;
                squared[c] += v * v;
            }
    double targetVariance = 0, maxVariance = 0;
    for (int c = 0; c < 3; ++c) {
        mean[c] /= n;
        const double v = squared[c] - n * mean[c] * mean[c];
        targetVariance += v;
        maxVariance = std::max(maxVariance, v);
    }
    if (maxVariance < 9 * n)
        return 0;
    const auto source = smooth(portrait);
    double best = 0;
    for (int dy = 0; dy <= 14; ++dy)
        for (int dx = 0; dx <= 14; ++dx) {
            std::array<int, 3> sum{};
            long long sumSq = 0, product = 0;
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x) {
                    const auto &a = source[(dy + y) * 56 + dx + x], &b = target[(7 + y) * 56 + 7 + x];
                    for (int c = 0; c < 3; ++c) {
                        sum[c] += a[c];
                        sumSq += a[c] * a[c];
                        product += a[c] * b[c];
                    }
                }
            double covariance = static_cast<double>(product), variance = static_cast<double>(sumSq);
            for (int c = 0; c < 3; ++c) {
                covariance -= mean[c] * sum[c];
                variance -= double(sum[c]) * sum[c] / n;
            }
            if (variance > 0)
                best = std::max(best, covariance / std::sqrt(variance * targetVariance));
        }
    return std::min(1., best);
}

Match CharacterLibrary::match(const Portrait& portrait) const {
    Match best;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& t = entries_[i];
        if (!t.image)
            continue;
        auto character = characterByName(t.binding);
        const double score = portraitScore(portrait, *t.image);
        if (score > best.similarity && score >= (character == Character::base ? .98 : .82))
            best = {static_cast<int>(i), character, score};
    }
    return best;
}
} // namespace lite::combat
