// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod: how thin (see-through when wet) a worn item is, guessed from its words (EditorID, model and texture paths).
// Shared by the game plugin and WetSim. Names are not used (they are translated).
#pragma once
#include <string>
#include <vector>

namespace wet
{
    enum class ArmorType : int { Unknown = 0, Clothing = 1, Light = 2, Heavy = 3 };

    struct ThinGuess
    {
        float thin = 0.0f;       // 0 opaque .. 1 very thin
        const char* reason = ""; // the word that decided it (for logs and the UI)
        float wetGloss = 1.0f;   // how glossy it gets when wet: cloth 1, leather / hide / fur 0 (it soaks and darkens, it does not shine)
        bool underwear = false;  // bra, panties...: see-through is scaled by its own setting
        bool hard = false;       // the shape's own words say metal, glass or a gem: water beads on it (used where the textures have no specular mask)
    };

    // text: EditorID + model path + texture paths, any case. isSkin: a skin item (SkinNaked...) -> never.
    ThinGuess GuessThin(const std::string& text, ArmorType type, bool isSkin);

    // The same for one shape of a worn model. A replacer puts very different parts into one model (a dress, a corset, panties, a buckle),
    // so each shape is judged by its own name and textures; the item's words (EditorID + model path) decide only when those say nothing.
    // Cube maps and skin textures are ignored (do not pass the environment map slot at all: its name is about the reflection,
    // "chitin_e_ebony", not about the cloth). Leather and underwear are found in both.
    ThinGuess GuessThinShape(const std::string& item, const std::string& shapeName, const std::vector<std::string>& textures, ArmorType type, bool isSkin);

    // (12-19, the user: "下着の見分けを強めて") underwear by whole words: "Bra01", "BraTop", "SportsBra", "inner_panties" (camel case,
    // digits and separators split the words; "bracer" and "bracelet" are not "bra")
    bool UnderwearWords(const std::string& text);
    // the same in an item's shown name, and its Japanese words (ブラジャー, ショーツ, 下着, .. "ブラ" but not ブラウス / ブラック)
    bool UnderwearName(const std::string& name);
}
