// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the mod's settings. See Settings.h.
#include "Settings.h"
#include <cmath>

#include "MenuApi.h"

namespace wetset
{
	namespace
	{
		enum Kind : int { kFloat, kBool, kInt };
		struct Item
		{
			const char* key;      // the control file's key
			const char* section;  // the file's section
			Kind        kind;
			float       def, lo, hi;
			const char* en;       // label
			const char* ja;
			const char* tipEn;
			const char* tipJa;
		};

		// The order is the order in the menu. "quality" is not stored: it is a button row that sets the cost items.
		constexpr Item kItems[] = {
			{ "on", "General", kBool, 1, 0, 1, "Enabled", "有効", "The whole mod.", "Mod 全体のオン・オフ。" },
			{ "timescale", "General", kFloat, 1, 0.2f, 10, "Speed of wetting and drying", "濡れる・乾く速さ", "1 = real time.", "1 で実時間。" },

			{ "ostim", "General", kBool, 1, 0, 1, "OStim scenes make you sweat", "OStim の場面で汗をかく", "The player's scene heats the player and the partners up (more with the excitement); a climax is a flush of sweat.",
				"主人公の場面で主人公と相手が熱くなる（興奮が高いほど）。絶頂で汗がどっと出る。" },
			{ "ostimBase", "General", kFloat, 0.45f, 0, 1, "Effort of a scene", "場面の運動量", "", "" },
			{ "ostimExcitement", "General", kFloat, 0.55f, 0, 1, "Extra effort at full excitement", "興奮が最大のときの上乗せ", "", "" },
			{ "orgasmBurst", "General", kFloat, 0.6f, 0, 1, "Flush of sweat at a climax", "絶頂の汗", "", "" },
			{ "fluids", "General", kBool, 1, 0, 1, "Arousal fluids", "性器の濡れ・糸を引く雫",
				"Slick at the vulva with arousal and in scenes (strands that hang and snap: the player), saliva around a mouth on genitals, and a partner's penis taking it on.",
				"arousal と場面で性器が濡れる（糸を引いて垂れる雫は主人公だけ）。口を使う場面では口の周りも。相手の男性器にも移る。" },
			{ "slickStrength", "General", kFloat, 1, 0, 2, "Strength of the arousal fluids", "性器の濡れの強さ", "", "" },
			{ "squirt", "General", kFloat, 1, 0, 2, "Squirting at her climax", "絶頂の潮吹き",
				"Clear water sprays from her at each climax (more and harder the more aroused she is): the player, and her female partners with the next setting. 0 = none, 1 = as made, up to 2 = more.",
				"絶頂のたびに透明な水が噴き出す（arousal が高いほど多く強く）。主人公と、次の設定がオンなら相手の女性も。0 で出さない、1 が標準、2 まで多く。" },
			{ "partnerClimax", "General", kBool, 1, 0, 1, "Climax fluids on partners too", "相手にも絶頂の液",
				"Her female partners in the player's scene squirt too, and a man's climax (the player's too) lands on, in or in the mouth of the woman nearest his tip. Off: the player only, as before. The white liquid shows on a partner's skin with \"Drops on scene partners' skin\" (Performance) on.",
				"主人公の場面にいる相手の女性も潮を吹き、男性（主人公も）の絶頂は先端に一番近い女性の肌・中・口に出る。オフで今までどおり主人公だけ。相手の肌の白い液は「シーンの相手の肌にも水滴」（性能）がオンのときに見える。" },
			{ "strandRate", "General", kFloat, 1, 0, 3, "Strands of slick", "糸を引く雫の多さ", "1 = a few (about one in 20 s at most); 0 = none.", "1 で控えめ（多くて 20 秒に 1 本ほど）。0 で出さない。" },
			{ "xray", "General", kBool, 1, 0, 1, "Pseudo X-Ray: the white liquid inside", "Pseudo X-Ray: 中の白い液",
				"With Pseudo X-Ray: the white liquid in her vagina and womb (the womb's wall too), and in her mouth and throat, shows in its windows. Without Pseudo X-Ray this does nothing (everything else works as usual).",
				"Pseudo X-Ray があれば、膣と子宮の中（子宮の壁も）、口と喉の中の白い液が窓に映る。Pseudo X-Ray が無ければ何もしない（ほかの機能はそのまま動く）。" },
			{ "xrayKeep", "General", kBool, 1, 0, 1, "Show the cross-section after the scene", "シーンの後も断面を見せる",
				"While white liquid is still in her, the womb's cross-section stays in Pseudo X-Ray after the scene. Needs the line Womb=1|WetWomb under [WindowGroups] in PseudoXRay.ini.",
				"中に白い液がある間は、シーンが終わっても Pseudo X-Ray で子宮の断面が見える。PseudoXRay.ini の [WindowGroups] に Womb=1|WetWomb の 1 行が要る。" },
			{ "skyrimNet", "General", kBool, 1, 0, 1, "Tell SkyrimNet how wet and sweaty people are", "SkyrimNet に濡れ・汗を伝える", "The decorator wetsweat_body (and kkds_skin for the player).",
				"デコレーター wetsweat_body（主人公は kkds_skin も）。" },
			{ "skyrimNetEvents", "General", kBool, 1, 0, 1, "SkyrimNet events for noticeable changes", "目立つ変化を SkyrimNet のイベントに", "Soaked by the rain, drenched in sweat, thin clothes gone see-through.",
				"雨でずぶ濡れ、汗だく、薄い服が透けた。" },
			{ "fluid", "Performance", kBool, 1, 0, 1, "Drops and trails on the skin", "肌を流れる水滴と跡", "The water that beads up and runs down the skin (GPU).",
				"肌の上で玉になって流れる水（GPU で計算）。" },
			{ "fluidSize", "Performance", kInt, 1024, 256, 1024, "Water texture size (body)", "水滴の解像度（体）", "1024, 512 or 256; the hands use half. Applies after a restart.",
				"1024・512・256。手はその半分。次の起動から。" },
			{ "fluidEvery", "Performance", kInt, 1, 1, 4, "Update the water every n-th frame", "水滴の更新（n フレームに 1 回）", "", "" },
			{ "fluidDrops", "Performance", kFloat, 1, 0.1f, 1, "Number of drops", "水滴の数（割合）", "", "" },
			{ "fluidFalls", "Performance", kBool, 1, 0, 1, "Drops falling off the body", "体から落ちる雫", "Drops that come off the skin fall through the air and hop on the ground.",
				"肌から離れた水滴が落ちて、地面ではねる。" },
			{ "steam", "Look", kBool, 1, 0, 1, "Steam and breath", "湯気と吐息",
				"A hot body breathes out visible puffs and steams; warm wet skin steams in the cold.",
				"体が熱いと吐く息が白く見え、肌から湯気が昇る。寒い所では濡れた暖かい肌から湯気が出る。" },
			{ "steamDensity", "Look", kFloat, 1, 0, 2, "Thickness of the steam", "湯気の濃さ", "", "" },
			{ "steamSize", "Look", kFloat, 1, 0.5f, 2, "Size of the steam", "湯気の大きさ", "", "" },
			{ "haze", "Look", kBool, 1, 0, 1, "Heat haze", "陽炎", "The air around a hot body shimmers.", "体が熱いと、周りの空気がゆらゆら揺れる。" },
			{ "hazeStrength", "Look", kFloat, 1, 0, 3, "Strength of the heat haze", "陽炎の強さ", "", "" },
			{ "steamColdBreath", "Look", kBool, 0, 0, 1, "Cold breath", "寒い所の白い息",
				"Breath shows in the cold too (off by default: Cold Breath NG does it).", "寒い所でも吐く息を白く見せる（既定はオフ: Cold Breath NG に任せる）。" },
			{ "fluidHead", "Performance", kBool, 1, 0, 1, "Drops on the face", "顔の水滴", "Water drops run down the face and the forehead too, and drip from the chin (hair keeps the scalp dry of drops).",
				"顔と額にも水滴が流れ、あごから落ちる（髪の下の頭皮には付かない）。" },
			{ "fluidBeads", "Look", kBool, 1, 0, 1, "Round drops on the skin", "肌の水滴を立体に", "The bigger drops on the skin are drawn as real round beads (the smaller ones stay as the skin's relief).",
				"肌の上の大きめの水滴を、本物の丸い粒として描く（小さい粒は肌の凹凸のまま）。" },
			{ "fluidBeadMin", "Look", kFloat, 0.2f, 0.05f, 1, "Smallest round drop", "立体にする粒の最小", "", "" },
			{ "fluidBeadHeight", "Look", kFloat, 0.6f, 0.15f, 1, "Height of round drops", "立体の粒の高さ", "", "" },
			{ "fluidRefract", "Look", kFloat, 1.0f, 0, 4, "Refraction through drops", "水滴の屈折", "The skin seen through a drop is shifted a little (0: off).",
				"水滴越しの肌が少しずれて見える（0 で出ない）。" },
			{ "fluidDarken", "Look", kFloat, 0.0f, 0, 1, "Darker skin under drops", "水滴の下の肌の暗さ",
				"How much the skin under a drop looks darker and deeper in colour (0: not at all, 1: strongest).",
				"水滴の下の肌を、どれだけ暗く・色濃く見せるか（0 で暗くしない、1 がいちばん強い）。" },
			{ "fluidShine", "Look", kFloat, 2.0f, 0, 4, "Shine of drops", "水滴のつや",
				"How much a drop on the skin shines and mirrors the sky and the surroundings, compared with the plain wet skin (1: the same).",
				"肌の水滴が、濡れた肌よりどれだけ光り、空や周りを映すか（1 で濡れた肌と同じ）。" },
			{ "fluidBeadMirror", "Look", kFloat, 1.0f, 0, 1, "Sky in round drops", "立体の水滴の映り込み",
				"How much a round drop mirrors the sky where the sky reaches the skin (more: brighter, glassier drops; 0: clear lenses only).",
				"立体の水滴が、空の見える所でどれだけ空を映すか（大きいほど明るくガラス玉のよう、0 で透明なレンズだけ）。" },
			{ "fluidShineMirror", "Look", kFloat, 0.0f, 0, 1, "Sky in flat drops", "平たい水滴の映り込み",
				"How much the flat drops and runs on the skin mirror the sky and the surroundings beyond the wet skin's own (0: as the wet skin).",
				"肌の平たい水滴や筋が、濡れた肌より余分に空や周りを映すか（0 で濡れた肌と同じ）。" },
			{ "tune11", "Performance", kBool, 1, 0, 1, "See-through of thin wet cloth", "薄い服の透け", "", "" },
			{ "npc", "Performance", kBool, 1, 0, 1, "Nearby NPCs too", "近くの NPC も",
				"Nearby humanoid NPCs get wet and sweat as well (drops on the skin: her scene partners only; see-through: women nearby, below).",
				"近くの人型の NPC も濡れて汗をかく（肌の水滴はシーンの相手だけ、透けは下の「近くの女性の透け」）。" },
			{ "npcMax", "Performance", kInt, 32, 0, 32, "How many NPCs at most", "NPC の人数（最大）", "", "" },
			{ "npcRange", "Performance", kFloat, 40, 5, 100, "NPC distance (metres)", "NPC の距離（m）", "", "" },
			{ "partnerFluid", "Performance", kBool, 1, 0, 1, "Drops on scene partners' skin", "シーンの相手の肌にも水滴",
				"Sweat drops and rain bead up and run down the skin of the player's OStim partners too (on the GPU, as on hers).",
				"主人公の OStim の相手の肌にも、汗の雫や雨が玉になって流れる（主人公と同じ GPU の計算）。" },
			{ "partnerFluidMax", "Performance", kInt, 3, 0, 3, "How many partners at most", "水滴が付く相手の人数（最大）", "The nearest partners first.", "近い相手から。" },
			{ "partnerFluidSize", "Performance", kInt, 512, 256, 1024, "Water texture size (partners)", "水滴の解像度（相手）",
				"1024, 512 or 256 (never more than the player's); the hands and the head use half. For the next partner.",
				"1024・512・256（主人公の解像度より大きくはならない）。手と頭はその半分。次に相手になった人から。" },
			{ "partnerFluidEvery", "Performance", kInt, 2, 1, 4, "Update partners' water every n-th frame", "相手の水滴の更新（n フレームに 1 回）", "", "" },
			{ "npcSee", "Performance", kBool, 1, 0, 1, "See-through on women nearby", "近くの女性の透け",
				"Followers first, then the nearest women in thin clothes: their wet or sweaty thin cloth shows the skin as the player's does (needs the see-through above).",
				"フォロワーを先に、薄い服を着た近くの女性も、濡れたり汗で張り付いたりした所が主人公と同じように透ける（上の「薄い服の透け」が要る）。" },
			{ "npcSeeMax", "Performance", kInt, 8, 0, 8, "How many women at most", "透ける女性の人数（最大）", "", "" },
			{ "npcSeeRange", "Performance", kFloat, 15, 5, 40, "See-through distance (metres)", "透けの距離（m）", "", "" },
			{ "useWfr", "Performance", kBool, 1, 0, 1, "WFR sweat patterns (when installed)", "WFR の汗の模様（入っていれば）", "", "" },

			{ "breath", "Breath", kBool, 1, 0, 1, "Breathing", "呼吸", "The chest rises and falls; deeper and faster with heat, exertion and arousal. Off while Arousal Heat is installed (it does the same).",
				"胸が上下する。体温・運動・arousal で深く速くなる。Arousal Heat が入っている間は動かない（同じ機能のため）。" },
			{ "breathBase", "Breath", kBool, 1, 0, 1, "A faint breath at rest", "安静時もかすかに呼吸", "", "" },
			{ "breathMouth", "Breath", kBool, 1, 0, 1, "The lips part when it is heavy", "荒い呼吸で口が開く", "", "" },
			{ "breathDepth", "Breath", kFloat, 1, 0, 2, "Depth", "深さ", "", "" },

			{ "coatBoost", "Look", kFloat, 1.3f, 0.5f, 3, "Strength of the water's reflections", "水の層の反射の強さ", "", "" },
			{ "fill", "Look", kFloat, 1, 0, 1, "Thick water fills the pores", "厚い水が毛穴を埋める", "", "" },
			{ "underSpec", "Look", kFloat, 0.15f, 0, 1, "Skin's own shine left under water", "水の下に残る肌のツヤ", "", "" },
			{ "clothCling", "Look", kFloat, 1, 0, 1, "Wet cloth shines only where it clings", "濡れた布: 張りついた所だけ光る", "", "" },
			{ "sweatAmount", "Look", kFloat, 1, 0, 2, "Amount of sweat (look)", "汗の量（見た目）", "", "" },
			{ "waterAmount", "Look", kFloat, 1, 0, 2, "Amount of water (look)", "水の量（見た目）", "", "" },
			{ "sweatGloss", "Look", kFloat, 0.85f, 0, 2, "Gloss of sweat and water", "汗・水のつや", "", "" },
			{ "clothDarken", "Look", kFloat, 0.55f, 0, 1, "Wet cloth darkens", "濡れた服の暗さ", "", "" },
			// (12-19, the user: "wfrのテクスチャの強さをスライダーで触れるように" / "肌と服を別々に 2 本") the look's wfrGain, wfrGainCloth
			{ "wfrGain", "Look", kFloat, 1.6f, 0, 3, "WFR texture strength (skin)", "WFR の強さ（肌）",
				"How strongly the WFR sweat textures pattern the sheen of wet and sweaty skin (needs WFR and its patterns on).",
				"WFR の汗のテクスチャが、濡れた肌・汗ばんだ肌のつやに模様を付ける強さ（WFR と「WFR の汗の模様」が要る）。" },
			{ "wfrGainCloth", "Look", kFloat, 0.35f, 0, 1.5f, "WFR texture strength (wet cloth)", "WFR の強さ（濡れた服）",
				"The same on wet cloth.", "濡れた服での同じ強さ。" },
			{ "seeWet", "Look", kFloat, 0.75f, 0, 1, "See-through when wet", "透け（濡れ）", "", "" },
			{ "seeSweat", "Look", kFloat, 1.0f, 0, 2, "See-through from sweat", "透け（汗）", "Sweat under thin cloth makes it cling to the skin and show it, before the cloth itself looks wet.",
				"薄い服の下の汗で、服が肌に張り付いて透ける（服そのものが濡れて見える前から）。" },
			{ "seeSkin", "Look", kFloat, 0.6f, 0, 1.5f, "Skin colour through light wet cloth", "透けた白い布の肌色",
				"White and other light thin cloth that is wet or sweaty and lies on the skin takes the colour of the skin under it.",
				"白など明るい薄い布が濡れたり汗で張り付いたりした所に、下の肌の色味が出る。" },
			{ "seeDry", "Look", kFloat, 0.12f, 0, 0.6f, "See-through of thin cloth when dry", "透け（乾いた薄い服）", "", "" },
			{ "seeMax", "Look", kFloat, 0.65f, 0, 1, "See-through limit", "透けの上限", "The most any cloth shows through, also where wet cloth lies on the skin.", "服が透ける最大の強さ。濡れた布が肌に張り付いた所も、ここまで。" },
			{ "itemTable", "Look", kBool, 1, 0, 1, "Item keywords and tables", "服ごとの指定（キーワード・表）",
				"Keywords on an item (WET_Sheer, WET_Opaque, WET_Thin50 ...) and the tables WetAndSweat_Items*.ini say how thin it is, instead of the guess from its words.",
				"服に付いたキーワード（WET_Sheer・WET_Opaque・WET_Thin50 など）と表 WetAndSweat_Items*.ini で、薄さを名前からの推測より優先する。" },
			{ "slaSheer", "Look", kFloat, 0.6f, 0, 1, "Thinness of SLO's transparent armor", "SLO の「透ける防具」の薄さ",
				"Items with SLA_ArmorTransparent are at least this thin (0 = ignore the keyword).",
				"SLA_ArmorTransparent の付いた品を、少なくともこの薄さにする（0 でキーワードを使わない）。" },
			{ "seeColored", "Look", kFloat, 0.15f, 0, 1, "See-through of coloured thin cloth", "色つきの薄い布の透け", "", "" },
			{ "fluidBump", "Look", kFloat, 2, 0, 6, "Relief of the drops", "水滴の凹凸", "", "" },
			{ "fluidInertia", "Look", kFloat, 1, 0, 1.5f, "Water follows the body's motion", "体の動きの慣性", "", "" },
			{ "dropLens", "Look", kFloat, 0.6f, 0, 3, "Drops as lenses (bright far side)", "水滴のレンズの明暗", "", "" },
			{ "clothDrops", "Look", kFloat, 1, 0, 1, "Rain drops on clothes", "服の雨粒", "", "" },
			{ "fallGlint", "Look", kFloat, 1, 0, 3, "Sun glint in falling drops", "落ちる雫のきらめき", "", "" },
			{ "fallSize", "Look", kFloat, 1, 0.5f, 2, "Size of falling drops", "落ちる雫の大きさ", "", "" },
			{ "hairWet", "Look", kFloat, 1, 0, 1, "Wet hair", "髪の濡れ", "Wet hair gets darker, its strands clump together and its highlights get sharper.",
				"濡れた髪は暗くなり、毛束がまとまり、ハイライトが鋭くなる。" },
			{ "faceShine", "Look", kFloat, 1, 0, 1, "Shine on the face", "顔のテカリ", "How much the sweat and water shine on the face and head (0: none; the body is not changed).",
				"顔と頭の汗・水のつやの強さ（0 で出ない。体は変わらない）。" },
		};
		constexpr int kCount = static_cast<int>(std::size(kItems));

		std::mutex                            g_lock;
		float                                 g_value[kCount];
		bool                                  g_japanese = false;
		std::wstring                          g_file;
		std::chrono::steady_clock::time_point g_changed{};
		bool                                  g_dirty = false;

		std::wstring Wide(const char* a_s)
		{
			std::wstring w;
			for (const char* p = a_s; *p; ++p) {
				w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));  // keys and sections are ASCII
			}
			return w;
		}

		float Clamp(const Item& it, float v)
		{
			v = std::clamp(v, it.lo, it.hi);
			if (it.kind == kBool) {
				return v > 0.5f ? 1.0f : 0.0f;
			}
			if (it.kind == kInt) {
				v = std::round(v);
				if (std::string_view(it.key) == "fluidSize" || std::string_view(it.key) == "partnerFluidSize") {
					v = v >= 768 ? 1024.0f : (v >= 384 ? 512.0f : 256.0f);
				}
			}
			return v;
		}

		void SetPreset(int a_quality)  // 3 high (the defaults), 2 medium, 1 low, 0 = no drops and no see-through
		{
			auto set = [](const char* a_key, float a_v) {
				for (int i = 0; i < kCount; ++i) {
					if (std::string_view(kItems[i].key) == a_key) {
						g_value[i] = Clamp(kItems[i], a_v);
					}
				}
			};
			set("fluid", a_quality >= 1 ? 1.0f : 0.0f);
			set("fluidSize", a_quality >= 3 ? 1024.0f : (a_quality == 2 ? 512.0f : 256.0f));
			set("fluidEvery", a_quality >= 3 ? 1.0f : 2.0f);
			set("fluidDrops", a_quality >= 3 ? 1.0f : (a_quality == 2 ? 0.6f : 0.35f));
			set("tune11", a_quality >= 1 ? 1.0f : 0.0f);
			// (stage A3) the partners' water and the women's see-through
			set("partnerFluid", a_quality >= 1 ? 1.0f : 0.0f);
			set("partnerFluidMax", a_quality >= 3 ? 3.0f : (a_quality == 2 ? 2.0f : 1.0f));
			set("partnerFluidSize", a_quality >= 2 ? 512.0f : 256.0f);
			set("partnerFluidEvery", 2.0f);
			set("npcSee", a_quality >= 1 ? 1.0f : 0.0f);
			set("npcSeeMax", a_quality >= 3 ? 8.0f : (a_quality == 2 ? 4.0f : 2.0f));
		}

		// (public build) the items of the explicit add-on: shown and used only with it
		bool ExplicitItem(std::string_view a_key)
		{
			return a_key == "fluids" || a_key == "slickStrength" || a_key == "squirt" || a_key == "partnerClimax" || a_key == "strandRate" || a_key == "xray" ||
			       a_key == "xrayKeep";
		}

		void __stdcall Render()
		{
			std::scoped_lock l(g_lock);
			const bool       ja = g_japanese;
			bool             changed = false;
			const char*      section = "";
			for (int i = 0; i < kCount; ++i) {
				const Item& it = kItems[i];
				if (!ExplicitInstalled() && ExplicitItem(it.key)) {
					continue;
				}
				if (std::string_view(it.section) != section) {
					section = it.section;
					const std::string_view s = section;
					KKMenu::SeparatorText(s == "General" ? (ja ? "全般" : "General") : (s == "Performance" ? (ja ? "負荷" : "Performance") : (s == "Breath" ? (ja ? "呼吸" : "Breathing") : (ja ? "見た目" : "Look"))));
					if (s == "Performance") {
						// presets: one click sets the items below
						const char* names[4]{ ja ? "最小" : "Minimum", ja ? "低" : "Low", ja ? "中" : "Medium", ja ? "高" : "High" };
						KKMenu::Text(ja ? "まとめて設定:" : "Presets:");
						for (int q = 3; q >= 0; --q) {
							KKMenu::SameLine();
							if (KKMenu::Button(names[q])) {
								SetPreset(q);
								changed = true;
							}
						}
						KKMenu::TextWrapped(ja ? "乾いている間は、設定に関係なく処理は行われません。" : "While an actor is dry nothing is computed, whatever is set here.");
					}
				}
				const char* label = ja ? it.ja : it.en;
				float&      v = g_value[i];
				if (it.kind == kBool) {
					bool b = v > 0.5f;
					if (KKMenu::Checkbox(label, &b)) {
						v = b ? 1.0f : 0.0f;
						changed = true;
					}
				} else if (it.kind == kInt) {
					int n = static_cast<int>(v);
					if (KKMenu::SliderInt(label, &n, static_cast<int>(it.lo), static_cast<int>(it.hi))) {
						v = Clamp(it, static_cast<float>(n));
						changed = true;
					}
				} else {
					if (KKMenu::SliderFloat(label, &v, it.lo, it.hi)) {
						v = Clamp(it, v);
						changed = true;
					}
				}
				const char* tip = ja ? it.tipJa : it.tipEn;
				if (tip && *tip) {
					KKMenu::Tooltip(tip);
				}
			}
			KKMenu::Spacing();
			if (KKMenu::Button(ja ? "すべて既定に戻す" : "Reset everything")) {
				for (int i = 0; i < kCount; ++i) {
					g_value[i] = kItems[i].def;
				}
				changed = true;
			}
			KKMenu::SameLine();
			if (KKMenu::Button(g_japanese ? "English" : "日本語")) {
				g_japanese = !g_japanese;
				changed = true;
			}
			if (changed) {
				g_changed = std::chrono::steady_clock::now();
				g_dirty = true;
			}
		}
	}

	bool ExplicitInstalled()
	{
		static const bool installed = [] {
			std::error_code ec;
			return std::filesystem::exists(std::filesystem::current_path(ec) / L"Data" / L"SKSE" / L"Plugins" / L"SoakedThrough_Explicit.ini", ec);
		}();
		return installed;
	}

	void Load()
	{
		std::scoped_lock l(g_lock);
		std::error_code  ec;
		g_file = (std::filesystem::current_path(ec) / L"Data" / L"SKSE" / L"Plugins" / L"WetAndSweat.ini").wstring();
		g_japanese = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE;
		wchar_t buf[64];
		if (GetPrivateProfileStringW(L"General", L"language", L"", buf, 64, g_file.c_str()) > 0) {
			g_japanese = buf[0] == L'j' || buf[0] == L'J';
		}
		for (int i = 0; i < kCount; ++i) {
			const Item& it = kItems[i];
			g_value[i] = it.def;
			if (GetPrivateProfileStringW(Wide(it.section).c_str(), Wide(it.key).c_str(), L"", buf, 64, g_file.c_str()) > 0) {
				wchar_t*    end = nullptr;
				const float v = std::wcstof(buf, &end);
				if (end != buf && std::isfinite(v)) {   // (12-19 review) "nan" parses, and clamp keeps a NaN
					g_value[i] = Clamp(it, v);
				}
			}
		}
	}

	void RegisterMenu()
	{
		if (KKMenu::Installed()) {
			KKMenu::AddSectionItem("Soaked Through/Settings", Render);
		}
	}

	bool Japanese()
	{
		std::scoped_lock l(g_lock);
		return g_japanese;
	}

	std::vector<std::pair<std::string, float>> Pairs()
	{
		std::scoped_lock                           l(g_lock);
		std::vector<std::pair<std::string, float>> out;
		out.reserve(kCount);
		for (int i = 0; i < kCount; ++i) {
			out.emplace_back(kItems[i].key, g_value[i]);
		}
		return out;
	}

	void Tick()
	{
		std::vector<std::pair<int, float>> write;
		bool                               ja;
		std::wstring                       file;
		{
			std::scoped_lock l(g_lock);
			if (!g_dirty || std::chrono::steady_clock::now() - g_changed < 1s || g_file.empty()) {
				return;
			}
			g_dirty = false;
			for (int i = 0; i < kCount; ++i) {
				write.emplace_back(i, g_value[i]);
			}
			ja = g_japanese;
			file = g_file;
		}
		WritePrivateProfileStringW(L"General", L"language", ja ? L"ja" : L"en", file.c_str());
		for (const auto& [i, v] : write) {
			const Item&        it = kItems[i];
			const std::wstring text = it.kind == kFloat ? std::format(L"{:.3f}", v) : std::format(L"{}", static_cast<int>(v));
			WritePrivateProfileStringW(Wide(it.section).c_str(), Wide(it.key).c_str(), text.c_str(), file.c_str());
		}
	}
}
