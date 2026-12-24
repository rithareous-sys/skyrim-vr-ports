Soaked Through - Wet Sweat and See-Through 1.2（日本語）

Soaked Through - Wet Sweat and See-Through（日本語）
雨や水で濡れ、体を動かせば汗をかき、薄い服が濡れたところから透けていく。

免責（そのままの共有です）
この Mod は、自分のゲームのために作ったものを共有しているだけです。不具合への対応、要望への対応、サポート、あなたの環境での動作の保証はできません。使うのは自己責任でお願いします。セーブのバックアップを取ってから使ってください。

AI 生成物です
この Mod は、生成 AI（Anthropic の Claude）で作りました。私の指示と自分のゲームでの確認のもとで、AI が SKSE プラグインの C++ のコード、HLSL のシェーダーとシェーダーのパッチ、Papyrus のスクリプト、ビルド・配布物を作るスクリプト、この説明文、説明書、英語と日本語の翻訳を作りました。ファイルに入っている少しのメッシュとテクスチャは、AI が書いたスクリプトで作ったか、ゲームの物を作り直した物です（THIRD_PARTY_NOTICES.txt）。画像を生成する AI は使っていません。

何をする Mod か
濡れる、汗をかく、そして服が透ける。水に入ったり雨に当たったりすると、水面の高さまで、上から順に濡れていきます。走る・戦う・重い鎧を着る・暑い所にいると、額・首・胸・背中から汗をかき、動くほど汗の量が増えます。
薄い服は、濡れたところから動的に透けていきます。雨でずぶ濡れになったシャツや汗で張り付いた服は、濡れた所だけ下の肌が透けて見え、乾くとまた透けなくなります。厚い布・革・金属は透けず、明るく薄い布ほどよく透けます。

機能

- Arousal Heat を統合: 以前公開した 私のMODのArousal Heat の機能は Soaked Through に統合されました。
- 部位ごとの濡れと汗: 体の約 26 の部位が、それぞれ水と汗を持ちます。雨は上を向いた所から、水は水面の高さまで、汗は実際に汗をかく所から。時間とともに乾き、服は肌より遅く乾きます。
- 屋根の下では濡れない: 軒下・橋の下などでは雨に濡れません。頭・胸・腰の上に空がどれだけ見えるかで決めます。NPC も同じです。
- 肌に張り付く服: 雨や汗で、薄い服が丸く柔らかい斑になって肌に張り付きます。濡れて透けた服には、うっすら肌の血色が乗ります（設定）。下着は透けにくくしています。
- 透ける服: 服の薄さは、名前の言葉（silk・linen・dress・sheer・lace・robe・shirt・swim など）と種類（重装は透けない）から推測します。キーワード（WET_Sheer・WET_Opaque・WET_Thin50 など、Keyword Item Distributor で付ける）と手書きの表（WetAndSweat_Items*.ini）で上書きできます。SLO の SLA_ArmorTransparent の付いた服は薄い服として扱います。とても薄い服は乾いていても少し透けます（設定）。設定の「See-through check」のページで、主人公と近くの女性の着ている服ごとに、透けの値と理由（部品ごとも）を見られます。服ごとに、透け具合（自動・透けない・値）と下着として扱うかを指定できます（WetAndSweat_Items_User.ini に保存）。
- 濡れた肌・服・髪: 肌には水の層のつや、濡れた服は暗くなって張り付き、濡れた髪は暗くなって毛束がまとまります。
- 肌を流れる水滴（GPU）: 水が玉になり、重力と体の動きに合わせて流れ落ち、薄い跡を残し、ほかの粒と合わさり、あご・指先・裾から落ちて地面ではねます。
- 湯気・吐息・陽炎: 体が熱いと吐く息が白く見え、寒い所では濡れた暖かい肌から湯気が昇り、熱い体のまわりの空気が揺らぎます。荒い呼吸で胸が上下します。
- NPC にも: 近くの人も濡れて汗をかきます（最大 32 人、距離は設定）。薄い服を着た近くの女性も透けます。OStim の相手の肌にも水滴が流れます。
- OStim（任意）: 場面で興奮とともに主人公と相手の体が熱くなり、絶頂で汗がどっと出ます。
- SkyrimNet（任意）: 濡れ・汗の様子をデコレーターで伝え、目立つ変化（雨でずぶ濡れ、汗だく、服が透けた）をイベントにします。
- 設定: SKSE Menu Framework のページ（または WetAndSweat.ini）、品質のまとめ設定、英語と日本語。

オプションファイル: Explicit add-on（成人向け）
成人向けの内容です。本体には、透ける服のほかに性的な内容はありません。オプションファイル Soaked Through - Explicit add-on を入れると、OStim の場面で次のものが加わります。

- arousal による性器の濡れ、糸を引いて垂れる雫、口を使う場面の唾液、相手への濡れの移り
- 絶頂の潮吹き
- 男性の絶頂（相手でも主人公でも）: 先端に一番近い女性の肌にかかる白い液、中（あとで垂れてくる）、口の中。場面の相手の女性も絶頂で潮を吹く（設定「相手にも絶頂の液」）
- Pseudo X-Ray があれば、中の白い液が窓に映る

本体のあとに入れてください（ファイルを足すだけで、本体の DLL がそれを見つけて有効にします）。外せば止まります。

前提

- Skyrim AE（1.6.x）。確かめたのは 1.6.1170 だけです。SE 1.5.97 と VR は確かめていません。
- SKSE64、Address Library for SKSE Plugins
- Community Shaders、またはその派生の Open Shaders・Bottled Shaders。見た目は、Lighting と Utility のシェーダーがコンパイルされるときに足します（シェーダーのファイルは置き換えません）。ゲームで確かめたのは Community Shaders 1.9.0 系のビルド、Open Shaders 2.27.0、Bottled Shaders 2.0.19 です。Community Shaders 1.9.1・2.0 はコンパイルの検査は通っていますが、ゲームでは確かめていません。

任意:

- SKSE Menu Framework（設定のページ。無ければ Data\SKSE\Plugins\WetAndSweat.ini を書き換え）
- OStim Standalone（場面の汗。Explicit add-on には必要）
- SLO Aroused NG（arousal: 体温・呼吸、add-on では濡れ。OSL Aroused はまだ読みません）
- WFR - Sweaty Wet Skin のテクスチャ（入っていれば肌の汗の模様に使う。設定「WFR の汗の模様」）
- Keyword Item Distributor（服の薄さを決めるキーワード）
- SkyrimNet
- Pseudo X-Ray（Explicit add-on だけ）

導入
Mod マネージャーで入れてください。入れたあと・更新したあとの最初の起動は、Community Shaders（または Open / Bottled Shaders）がシェーダーを作り直すので時間がかかります。

互換性

- WFR の肌の濡れ・OSweat・DripSim と同じことをします。代わりに使ってください（WFR のテクスチャは汗の模様のために残してかまいません）。
- Arousal Heat: 入っていれば、呼吸と陽炎はそちらに任せます。
- Kagura Style Armor Break: 両方入れられます。それぞれが自分の分をシェーダーに足します。
- Open Shaders: Wetness Effects に、人物に独自の雨粒を付ける機能があります（「Enable Character Wet Drops」、既定で有効）。Soaked Through と一緒だと両方の粒が付きます。こちらの粒だけにしたいときは、Community Shaders のメニューの Wetness Effects でこの項目を切ってください。
- Bottled Shaders は、Horizon Fix（HorizonFix.dll）が入っていると自分の機能を全部止めます。そのときは Soaked Through の見た目も出ません。Bottled Shaders は Horizon Fix を外して使ってください。

Mod 作者の方へ: ほかの Mod から動かす
ほかの Mod から、濡らす・乾かす・汗をかかせる・火照らせる、（Explicit add-on があれば）絶頂の液を出す、その人だけこの Mod を止める、ができます。呼び方は 3 つで、中身は同じです。

- Papyrus: WetAndSweat.Soak(akActor, 0.6, "chest")、Dry、AddSweat、SweatBurst、AddHeat、Squirt、AddSlick、Cum、Suspend / Resume、BlockSeeThrough（全部 Source\Scripts\WetAndSweat.psc にあります。この版から GetApiVersion() は 2）。
- Mod イベント（依存不要）: akActor.SendModEvent("SoakedThrough_Soak", "chest", 0.6)（名前と引数は同じファイルに）。
- SKSE プラグイン: WetAndSweat::Soak(actor, 0.6f, "chest") など、ソースの api\WetAndSweatAPI.h に。

効くのは主人公と、この Mod が追っている人（近くの最大 32 人）です。Squirt と Cum は Explicit add-on が要ります。主人公と、API 3 からは主人公の場面の相手の女性にも効きます。

ソースとライセンス
GPL-3.0-or-later。ソースは Miscellaneous のファイルにあります。体の頂点の読み方の一部は AntiArc の DripSim（GPL-3.0）に倣っています。表記は THIRD_PARTY_NOTICES.txt。
