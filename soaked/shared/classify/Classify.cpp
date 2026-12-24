// SPDX-License-Identifier: GPL-3.0-or-later
#include "Classify.h"

#include <algorithm>
#include <cctype>

namespace wet
{
    namespace
    {
        struct Word { const char* w; float thin; };
        // materials that stay opaque. thin = the most this material lets through (0 = the type's own cap: clothing 0.15, armour 0.05)
        constexpr Word kOpaque[] = {
            { "steel", 0 }, { "iron", 0 }, { "plate", 0 }, { "daedric", 0 }, { "ebony", 0 }, { "dwarven", 0 }, { "orcish", 0 },
            { "glass", 0 }, { "dragon", 0 }, { "scale", 0 }, { "chain", 0 }, { "mail", 0 }, { "stalhrim", 0 }, { "bone", 0 },
            { "leather", 0 }, { "hide", 0 }, { "fur", 0 }, { "latex", 0 }, { "rubber", 0 }, { "metal", 0 }, { "gauntlet", 0 },
            { "boots", 0 }, { "helmet", 0 }, { "corset", 0 }, { "corcet", 0 }, { "denim", 0 }, { "jeans", 0 }, { "coat", 0 }, { "jacket", 0 },
            { "belt", 0 }, { "buckle", 0 }, { "strap", 0 }, { "pouch", 0 }, { "purse", 0 }, { "bag", 0 }, { "necklace", 0 }, { "choker", 0 },
            { "bracelet", 0 }, { "button", 0 }, { "knife", 0 }, { "knives", 0 }, { "thievesguild", 0 }, { "studded", 0 }, { "suede", 0 },
            // thick cloth: it soaks, but hardly shows what is under it
            { "cardigan", 0.25f }, { "sweater", 0.25f }, { "knit", 0.3f }, { "wool", 0.25f }, { "hoodie", 0.2f }, { "cloak", 0.2f },
        };
        constexpr Word kThin[] = {
            { "sheer", 1.0f }, { "transpar", 1.0f }, { "translu", 1.0f }, { "seethrough", 1.0f }, { "see-through", 1.0f },
            { "chiffon", 0.95f }, { "gauze", 0.95f }, { "veil", 0.9f }, { "lace", 0.9f }, { "negligee", 0.95f }, { "nightgown", 0.85f },
            { "lingerie", 0.85f }, { "silk", 0.85f }, { "bodystocking", 0.9f }, { "stocking", 0.8f }, { "pantyhose", 0.9f }, { "tights", 0.75f },
            { "mesh", 0.8f }, { "nets", 0.6f }, { "linen", 0.75f }, { "shirt", 0.75f }, { "blouse", 0.8f }, { "tunic", 0.6f },
            { "dress", 0.6f }, { "gown", 0.6f }, { "robe", 0.5f }, { "kimono", 0.55f }, { "yukata", 0.65f }, { "qipao", 0.55f },
            { "cheongsam", 0.55f }, { "swim", 0.6f }, { "bikini", 0.6f }, { "leotard", 0.55f }, { "yoga", 0.6f }, { "sport", 0.5f },
            { "maid", 0.45f }, { "nurse", 0.55f }, { "school", 0.5f }, { "uniform", 0.4f }, { "clothes", 0.45f }, { "cloth", 0.45f },
            { "skirt", 0.5f }, { "sleeve", 0.5f }, { "apron", 0.45f }, { "stole", 0.5f }, { "drape", 0.6f }, { "scarf", 0.45f }, { "shawl", 0.5f },
            { "thighhigh", 0.7f }, { "sailor", 0.6f }, { "gala", 0.6f }, { "camisole", 0.8f }, { "babydoll", 0.9f }, { "bodysuit", 0.55f },
        };
        constexpr const char* kLeather[] = { "leather", "hide", "fur", "suede", "thievesguild", "studded", "dbarmor", "forsworn", "savior", "nightingale", "wolf" };
        constexpr const char* kHard[] = { "steel", "iron", "plate", "daedric", "dwarven", "orcish", "glass", "dragon", "scale", "chain", "stalhrim",
                                          "metal", "gauntlet", "helmet", "buckle", "knife", "knives", "gem", "jewel", "necklace", "bracelet", "button" };
        constexpr const char* kUnderwear[] = { "_bra", "bra_", "bra.", "brassiere", "panty", "panties", "underwear", "thong", "pasties" };

        bool Has(const std::string& text, const char* w) { return text.find(w) != std::string::npos; }

        // lower case, and without the folder names that every path has ("meshes" would read as the cloth "mesh")
        std::string Clean(const std::string& in)
        {
            std::string t = in;
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            // (12-19 review) and words that hold a material's name without being it: "lace" in "replacer" / "place" / "palace"
            for (const char* drop : { "meshes", "textures", "replac", "palace", "place" }) {
                const std::string d = drop;
                for (std::size_t p = t.find(d); p != std::string::npos; p = t.find(d, p)) t.erase(p, d.size());
            }
            return t;
        }

        // textures that say nothing about the cloth: reflections (cube maps) and the skin under it
        bool Noise(const std::string& lower)
        {
            if (Has(lower, "cubemap")) return true;
            if (lower.size() > 6 && lower.compare(lower.size() - 6, 6, "_e.dds") == 0) return true;
            if (Has(lower, "actors\\character") || Has(lower, "actors/character")) return true;
            return false;
        }

        ThinGuess BestThin(const std::string& text, ArmorType type)
        {
            ThinGuess best{ type == ArmorType::Clothing ? 0.35f : 0.0f, "" };
            for (const auto& w : kThin)
                if (Has(text, w.w) && w.thin > best.thin) best = { w.thin, w.w };
            return best;
        }

        // the lowest cap an opaque material word in the text gives (thin = 2: none)
        ThinGuess FindCap(const std::string& text, ArmorType type)
        {
            const float typeCap = type == ArmorType::Clothing ? 0.15f : 0.05f;
            ThinGuess cap{ 2.0f, "" };
            for (const auto& w : kOpaque)
                if (Has(text, w.w)) {
                    const float c = w.thin > 0 ? w.thin : typeCap;
                    if (c < cap.thin) cap = { c, w.w };
                }
            return cap;
        }

        // a strong thin word ("sheer", "transparent") wins; otherwise an opaque material word caps it
        ThinGuess Combine(ThinGuess best, const ThinGuess& cap, ArmorType type)
        {
            if (best.thin < 0.95f && cap.thin < 2.0f) return { std::min(best.thin, cap.thin), cap.reason };
            if (type == ArmorType::Light) best.thin *= 0.8f;
            return best;
        }

        ThinGuess Core(const std::string& text, ArmorType type, bool isSkin)
        {
            if (isSkin) return { 0.0f, "skin item" };
            if (type == ArmorType::Heavy) return { 0.0f, "heavy armour" };
            if (Has(text, "skinnaked") || Has(text, "\\skin")) return { 0.0f, "skin item" };

            return Combine(BestThin(text, type), FindCap(text, type), type);
        }

        void Flags(ThinGuess& g, const std::string& text)
        {
            for (const char* w : kLeather)
                if (Has(text, w)) { g.wetGloss = 0.0f; break; }
            for (const char* w : kUnderwear)
                if (Has(text, w)) { g.underwear = true; g.thin = std::max(g.thin, 0.5f); g.reason = "underwear"; break; }
        }

        const char* DefaultReason(ArmorType type) { return type == ArmorType::Clothing ? "clothing" : "armour"; }
    }

    ThinGuess GuessThin(const std::string& textIn, ArmorType type, bool isSkin)
    {
        const std::string text = Clean(textIn);
        ThinGuess g = Core(text, type, isSkin);
        if (!g.reason[0]) g.reason = DefaultReason(type);
        if (!isSkin) Flags(g, text);
        return g;
    }

    ThinGuess GuessThinShape(const std::string& itemIn, const std::string& shapeName, const std::vector<std::string>& textures, ArmorType type, bool isSkin)
    {
        if (isSkin) return { 0.0f, "skin item" };
        if (type == ArmorType::Heavy) return { 0.0f, "heavy armour" };
        const std::string item = Clean(itemIn);
        std::string shape = Clean(shapeName) + ".";   // "Bra" reads as "bra." (the underwear word)
        for (const auto& t : textures) {
            if (t.empty()) continue;
            const std::string c = Clean(t);
            if (!Noise(c)) shape += " " + c;
        }
        if (Has(item, "skinnaked") || Has(item, "\\skin")) return { 0.0f, "skin item" };
        // how thin: the best word of the shape and the item together. What caps it: the shape's own material words;
        // the item's only when the shape says nothing at all (a plain strap of a steel cuirass is steel)
        const ThinGuess best = BestThin(shape + " " + item, type);
        ThinGuess cap = FindCap(shape, type);
        if (cap.thin >= 2.0f && !BestThin(shape, type).reason[0]) cap = FindCap(item, type);
        ThinGuess g = Combine(best, cap, type);
        if (!g.reason[0]) g.reason = DefaultReason(type);
        Flags(g, shape + " " + item);
        if (!g.underwear) {   // (12-19) by whole words too: "Bra01", "BraTop", "SportsBra"
            bool u = UnderwearWords(shapeName) || UnderwearWords(itemIn);
            for (const auto& t : textures)
                if (!u && !t.empty() && !Noise(Clean(t))) u = UnderwearWords(t);
            if (u) { g.underwear = true; g.thin = std::max(g.thin, 0.5f); g.reason = "underwear"; }
        }
        for (const char* w : kHard)
            if (Has(shape, w)) { g.hard = true; break; }
        return g;
    }

    namespace
    {
        constexpr const char* kUnderwearWords[] = { "bra", "bras", "bralette", "brassiere", "panty", "panties", "pantie", "thong", "thongs",
            "gstring", "underwear", "undies", "knickers", "briefs", "lingerie", "bikini", "pasties", "tanga", "fundoshi", "sarashi",
            "inner", "innerwear", "undergarment", "undergarments", "underbust", "shitagi" };

        bool UnderwearWord(std::string w)
        {
            while (!w.empty() && std::isdigit(static_cast<unsigned char>(w.back()))) w.pop_back();
            if (w.empty()) return false;
            for (const char* u : kUnderwearWords)
                if (w == u) return true;
            return false;
        }
    }

    bool UnderwearWords(const std::string& text)
    {
        std::string w;
        unsigned char prev = 0;
        auto flush = [&]() { const bool hit = UnderwearWord(w); w.clear(); return hit; };
        for (const char ch : text) {
            const auto c = static_cast<unsigned char>(ch);
            if (c >= 0x80 || !std::isalnum(c)) {   // a separator (and any byte of a non-ASCII letter)
                if (flush()) return true;
                prev = 0;
                continue;
            }
            // a new word where a capital follows a small letter ("SportsBra"), or a letter follows a digit ("01Bra")
            if (!w.empty() && ((std::isupper(c) && std::islower(prev)) || (std::isalpha(c) && std::isdigit(prev)))) {
                if (flush()) return true;
            }
            w += static_cast<char>(std::tolower(c));
            prev = c;
        }
        return flush();
    }

    bool UnderwearName(const std::string& name)
    {
        if (UnderwearWords(name)) return true;
        static const char* const kJa[] = { "ブラジャー", "ブラレット", "スポブラ", "ナイトブラ", "下着", "ショーツ", "パンティ", "ランジェリー",
            "ビキニ", "インナー", "ふんどし", "褌", "Tバック", "サラシ", "さらし", "ニプレス", "肌着" };
        for (const char* j : kJa)
            if (name.find(j) != std::string::npos) return true;
        // "ブラ" on its own (a bra) but not ブラウス (blouse), ブラック (black), ブランド, ブラシ, ブラスト, ブライダル, ブラド
        static const std::string kBra = "ブラ";
        static const char* const kNot[] = { "ウ", "ッ", "ン", "シ", "ス", "イ", "ド" };
        for (std::size_t p = name.find(kBra); p != std::string::npos; p = name.find(kBra, p + kBra.size())) {
            const std::string next = name.substr(p + kBra.size(), 3);
            bool other = false;
            for (const char* n : kNot)
                if (next == n) { other = true; break; }
            if (!other) return true;
        }
        return false;
    }
}
