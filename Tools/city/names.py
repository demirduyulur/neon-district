"""The invented businesses of Amagiri (天霧). Signs, shops, screens and vending machines all take their names from here.

Everything is made up. Before a name goes in, it's checked for real companies, shops, products and people.

    import names
    names.BRANDS             all of them, in a fixed order
    names.of_kind("ramen")   the ones of one kind
    names.BY_ID["foxfuse"]   one of them
    names.font(brand.font)   the font file for its Japanese name, names.font(brand.latin_font) for the Latin one
    names.lines(brand.japanese)  the name in lines for a square sign
    names.WORDS["ramen"]     what else is written on such a shop (menus, notices), Japanese only

main is the brand's ground color, accent the color of its letters. Both are sRGB, "#RRGGBB".
Run it to check the list: names.py
"""
from collections import namedtuple
from pathlib import Path

DISTRICT = ("Amagiri", "天霧")
FONTS = Path.home() / "UnrealProjects/neon-assets/fonts"
FONT_FILES = {
    # with kanji and kana
    "dela": "delagothicone_DelaGothicOne-Regular.ttf",  # very heavy
    "reggae": "reggaeone_ReggaeOne-Regular.ttf",  # sharp, loud
    "rocknroll": "rocknrollone_RocknRollOne-Regular.ttf",  # round, pop
    "dot": "dotgothic16_DotGothic16-Regular.ttf",  # pixels
    "rampart": "rampartone_RampartOne-Regular.ttf",  # hollow blocks
    "yusei": "yuseimagic_YuseiMagic-Regular.ttf",  # felt pen
    "noto": "notosansjp_NotoSansJP[wght].ttf",  # neutral, set the weight to 700 or more
    "maru": "zenmarugothic_ZenMaruGothic-Black.ttf",  # soft
    "mincho": "shipporimincho_ShipporiMincho-ExtraBold.ttf",  # elegant
    "potta": "pottaone_PottaOne-Regular.ttf",  # brush pen
    # Latin only
    "tiltneon": "tiltneon_TiltNeon[XROT,YROT].ttf",
    "monoton": "monoton_Monoton-Regular.ttf",
    "rajdhani": "rajdhani_Rajdhani-Bold.ttf",
    "orbitron": "orbitron_Orbitron[wght].ttf",
    "bungee": "bungee_Bungee-Regular.ttf",
    "teko": "teko_Teko[wght].ttf",
}
KINDS = ("konbini", "ramen", "izakaya", "arcade", "karaoke", "fashion", "sneakers", "drugstore", "electronics", "records", "cafe", "flowers",
         "hotel", "bar", "parking", "laundry", "sushi", "curry", "beauty", "dentist", "school", "finance", "club", "gym", "books", "cosmetics",
         "telecom", "drink", "watch", "movie", "game")

Brand = namedtuple("Brand", "id latin japanese kind main accent font latin_font slogan english")

BRANDS = [Brand(*row) for row in (
    ("yoakestop", "Yoake Stop", "よあけストップ", "konbini", "#0B3C9C", "#FF8A1E", "maru", "bungee", "夜のとなりに、いつもある。", "Right next to the night"),
    ("lantern24", "Lantern 24", "ランタン24", "konbini", "#E2372B", "#FFE8B0", "dela", "bungee", "あかり、二十四時間。", "Always lit"),
    ("kumonoma", "Kumonoma", "くものま", "konbini", "#1AA6B7", "#FFFFFF", "maru", "rajdhani", "ちょっと寄り道、くものま。", "A gap in the clouds"),
    ("hotarustand", "Hotaru Stand", "ほたるスタンド", "konbini", "#0F6B3C", "#D9F24B", "maru", "bungee", "帰り道に、ひとつ光。", "One light on your way home"),
    ("kasadoko", "Kasadoko", "カサドコ", "konbini", "#F2C21B", "#1B1B3A", "rocknroll", "bungee", "雨の日も、カサドコ。", "Rain? Kasadoko."),

    ("doshaburiken", "Doshaburi-ken", "どしゃぶり軒", "ramen", "#B3160F", "#FFD23F", "potta", "bungee", "本日も大雨、大盛り。", "Big rain, big bowls"),
    ("kirigitsune", "Kirigitsune", "麺屋 霧狐", "ramen", "#16121F", "#FF6A2B", "reggae", "bungee", "狐も並ぶ、夜の一杯。", "Even foxes queue"),
    ("ryukushami", "Ryu no Kushami", "龍のくしゃみ", "ramen", "#D11F1F", "#FFF1C9", "reggae", "bungee", "ひとくちで、火を吹く。", "One bite, breathe fire"),
    ("chidoriashi", "Chidori-ashi", "千鳥足らーめん", "ramen", "#F0A01E", "#40120A", "yusei", "bungee", "〆の一杯、まっすぐ帰れ。", "The last bowl before home"),
    ("gankutsu", "Gankutsu", "豚骨 巌窟", "ramen", "#101010", "#F3E3C3", "mincho", "teko", "骨の髄まで、二十時間。", "Twenty hours to the marrow"),
    ("mayonakashoyu", "Mayonaka Shoyu", "真夜中醤油", "ramen", "#2A1208", "#FFB347", "dela", "teko", "深夜二時がいちばんうまい。", "Best at 2 a.m."),
    ("unpoken", "Unpo-ken", "雲歩軒", "ramen", "#8E1B2E", "#FFE6A0", "mincho", "teko", "雲を踏むような、細麺。", "Like walking on clouds"),
    ("jigokukaidan", "Jigoku Kaidan", "地獄階段", "ramen", "#1A0505", "#FF2A1A", "reggae", "bungee", "一段ずつ、辛くなる。", "Every step is hotter"),

    ("tanukinegoto", "Tanuki no Negoto", "狸の寝言", "izakaya", "#5B2E12", "#FFD89A", "yusei", "teko", "嘘みたいに安い、ほんとの話。", "Too cheap to be true"),
    ("nihaimenouso", "Nihaime no Uso", "二杯目の嘘", "izakaya", "#3A0D2E", "#FF9EC4", "mincho", "teko", "一杯だけ、と言ったのに。", "You said just one"),
    ("kemuribancho", "Kemuri Bancho", "けむり番長", "izakaya", "#141414", "#FF5A1F", "potta", "bungee", "焼き場から、目をそらすな。", "Eyes on the grill"),
    ("kappawasure", "Kappa no Wasuremono", "河童の忘れもの", "izakaya", "#0C5A3A", "#D8F5A2", "yusei", "teko", "きゅうり一本、三十円。", "One cucumber, thirty yen"),
    ("oninohirune", "Oni no Hirune", "鬼の昼寝", "izakaya", "#B0201A", "#FFF0D0", "reggae", "teko", "昼から飲める、鬼の隠れ家。", "The demon drinks at noon"),
    ("akachochin6", "Akachochin No. 6", "赤提灯六号", "izakaya", "#C81414", "#FFFFFF", "mincho", "teko", "六号の灯りは、消えない。", "Lantern six never goes out"),
    ("kaitei2", "Kaitei Nichome", "海底二丁目", "izakaya", "#06304F", "#62E0FF", "rocknroll", "teko", "刺身は、海の底から直送。", "Straight from the sea floor"),
    ("kushirakurai", "Kushi Rakurai", "串落雷", "izakaya", "#1B1030", "#FFE14A", "reggae", "bungee", "一本で、しびれる。", "One skewer, one strike"),
    ("yonakidori", "Yonakidori", "夜鳴き鶏", "izakaya", "#F05A1A", "#2A0A02", "potta", "teko", "夜に鳴く、焼きたて。", "It crows at night"),
    ("hashigonoue", "Hashigo no Ue", "はしごの上", "izakaya", "#123C2B", "#FFC861", "yusei", "teko", "もう一軒は、上にある。", "The next one is upstairs"),
    ("nagagutsu", "Nagagutsu Sakaba", "長靴酒場", "izakaya", "#0E4FA8", "#FFE25A", "rocknroll", "bungee", "雨の日は、一杯半額。", "Half price when it rains"),

    ("pixelsento", "Pixel Sento", "ピクセル銭湯", "arcade", "#2417A8", "#5CF2FF", "dot", "orbitron", "肩までつかる、ドットの湯。", "Soak in pixels"),
    ("megatanuki", "Mega Tanuki", "メガタヌキ", "arcade", "#E0127A", "#FFE94A", "dela", "bungee", "遊べ、化かされろ。", "Play. Get tricked."),
    ("coinrain", "Coin Rain", "コインレイン", "arcade", "#0B0B2A", "#FFC21A", "dot", "orbitron", "百円の雨が降る。", "It is raining coins"),
    ("zunzun", "Zunzun Town", "ズンズンタウン", "arcade", "#7A12D6", "#3DF5C8", "rocknroll", "bungee", "音ゲー、全台つながる。", "Every beat connected"),
    ("cranegokuraku", "Crane Gokuraku", "クレーン極楽", "arcade", "#E8207F", "#FFFFFF", "potta", "bungee", "あと百円で、極楽。", "One more coin to paradise"),

    ("utagoerocket", "Utagoe Rocket", "歌声ロケット", "karaoke", "#1230C8", "#FFE93B", "dela", "bungee", "声が、宇宙まで届く。", "Your voice reaches space"),
    ("nodobotoke", "Karaoke Nodobotoke", "カラオケのどぼとけ", "karaoke", "#D8183C", "#FFFFFF", "rocknroll", "bungee", "朝まで、のどぼとけ。", "Until your throat gives up"),
    ("zekkyoroom", "Zekkyo Room", "絶叫ルーム", "karaoke", "#101018", "#FF2E6E", "reggae", "bungee", "となりの部屋には聞こえません。", "Nobody next door can hear"),
    ("echocastle", "Echo Castle", "エコーキャッスル", "karaoke", "#4B1FA6", "#FFB8F0", "maru", "monoton", "エコー、強めで。", "Extra echo, please"),
    ("singfog", "Sing Sing Fog", "シングシングフォグ", "karaoke", "#0A7C8C", "#E8FFF6", "maru", "tiltneon", "霧の夜は、歌う夜。", "Foggy nights are for singing"),
    ("gozen2", "Karaoke 2 A.M.", "カラオケ午前二時", "karaoke", "#070B24", "#8CF04A", "dela", "orbitron", "終電？知らない曲ですね。", "Last train? Not on our list"),

    ("kasurineo", "Kasuri Neo", "カスリネオ", "fashion", "#F4F4F0", "#1A1A1A", "noto", "rajdhani", "柄は、記憶だ。", "Patterns remember"),
    ("fogtailor", "Fog Tailor", "フォグテーラー", "fashion", "#20242C", "#C9D6E8", "mincho", "rajdhani", "霧の寸法、承ります。", "Measured in mist"),
    ("mothwing", "Mothwing", "モスウィング", "fashion", "#0A0A0A", "#FF4D2E", "rocknroll", "bungee", "光に集まれ。", "Come to the light"),
    ("nijimushi", "Nijimushi", "虹虫", "fashion", "#D81670", "#3CF0FF", "rampart", "bungee", "地味は、冬眠中。", "Dull is hibernating"),
    ("kageshoten", "Kage & Sons", "影商店", "fashion", "#0D0D0D", "#EDEDED", "mincho", "rajdhani", "影にも、仕立てを。", "Tailoring for shadows"),
    ("crowless", "Crowless", "クロウレス", "fashion", "#15151C", "#9B7BFF", "noto", "orbitron", "黒より黒い夜に。", "Blacker than black"),
    ("hyakuya", "Hyakuya Department Store", "百夜百貨店", "fashion", "#7C0F2B", "#F6D58A", "mincho", "monoton", "百の夜に、百の品。", "A hundred nights, a hundred things"),
    ("raincoatclub", "Raincoat Club", "レインコート倶楽部", "fashion", "#FFD400", "#101010", "maru", "bungee", "濡れる街の、正装。", "Formal wear for a wet city"),
    ("aiiromondai", "Indigo Problem", "藍色問題", "fashion", "#12265E", "#E9E3D0", "mincho", "rajdhani", "穿くほど、答えは青い。", "The answer gets bluer"),
    ("silkrobot", "Silk Robot", "シルクロボット", "fashion", "#E9E6FF", "#3A1FD0", "maru", "orbitron", "やわらかい未来。", "A softer future"),
    ("kutsushitabank", "Sock Bank", "靴下銀行", "fashion", "#1D8F4E", "#FFF6D6", "maru", "bungee", "片方だけでも、預かります。", "We even keep single socks"),
    ("zerosleeve", "Zero Sleeve", "ゼロスリーブ", "fashion", "#E84E00", "#FFF4E6", "dela", "teko", "袖は、もういらない。", "No more sleeves"),

    ("puddlejump", "Puddle Jump", "パドルジャンプ", "sneakers", "#0085C7", "#FFF200", "rocknroll", "bungee", "水たまりは、助走だ。", "Every puddle is a run-up"),
    ("solefox", "Sole Fox", "ソールフォックス", "sneakers", "#FF6B1A", "#111111", "dela", "bungee", "速い狐は、靴がちがう。", "Fast foxes wear better shoes"),
    ("kicksshrine", "Kicks Shrine", "キックス神社", "sneakers", "#E01E25", "#FFFFFF", "reggae", "bungee", "足もとに、ご利益。", "Blessings for your feet"),
    ("ninelaces", "Nine Laces", "ナインレース", "sneakers", "#0E0E12", "#B6FF3B", "noto", "teko", "九回結べば、飛べる。", "Tie nine times and fly"),
    ("gripdrip", "Grip & Drip", "グリップドリップ", "sneakers", "#6A00F4", "#FFE600", "rocknroll", "bungee", "濡れても、すべらない。", "Wet streets, no slip"),

    ("amefurashi", "Kusuri no Amefurashi", "くすりのあめふらし", "drugstore", "#FFE100", "#D6001C", "maru", "bungee", "雨の日は、ポイント五倍。", "Five times the points in the rain"),
    ("drugcomet", "Drug Comet", "ドラッグコメット", "drugstore", "#0046C8", "#FFF04A", "dela", "bungee", "彗星より、早く効く。", "Faster than a comet"),
    ("yofukashi", "Yofukashi Pharmacy", "夜ふかし薬局", "drugstore", "#0D6E5A", "#E9FFB8", "maru", "rajdhani", "眠れない夜の、となりに。", "Here when you can't sleep"),
    ("medimochi", "Medi Mochi", "メディもち", "drugstore", "#F0669C", "#FFFFFF", "maru", "bungee", "もちっと、元気。", "Soft and well"),
    ("kerodrug", "Drug Kerokero", "ドラッグけろけろ", "drugstore", "#1F9A36", "#FFFFFF", "potta", "bungee", "けろりと治る。", "Better in a hop"),

    ("denkikujira", "Denki Kujira", "でんきクジラ", "electronics", "#0057D9", "#FFFFFF", "dela", "bungee", "大きい店の、小さい値段。", "Big shop, small prices"),
    ("voltalley", "Volt Alley", "ボルト横丁", "electronics", "#FFD000", "#101010", "rocknroll", "orbitron", "部品なら、なんでも。", "Any part you need"),
    ("handagote", "Handagote", "はんだごて百貨", "electronics", "#C7361E", "#FFF2D8", "noto", "orbitron", "直せば、まだ動く。", "Fix it and it runs"),
    ("kyoryudenki", "Kyoryu Denki", "恐竜電機", "electronics", "#0C7F3F", "#FFF34D", "dela", "bungee", "絶滅しない、安さ。", "Prices that never go extinct"),
    ("ohmsgarden", "Ohm's Garden", "オームの庭", "electronics", "#131A2A", "#57FFB0", "dot", "orbitron", "抵抗は、たのしい。", "Resistance is fun"),
    ("nejitohane", "Neji to Hane", "ねじとはね", "electronics", "#F2EEE3", "#D4402B", "yusei", "rajdhani", "飛ばない機械に、羽を。", "Wings for machines"),

    ("bmennoame", "B-Side Rain", "B面の雨", "records", "#141233", "#FF8CC6", "mincho", "monoton", "針を落とせば、雨の音。", "Drop the needle, hear the rain"),
    ("harinoue", "Hari no Ue", "針の上", "records", "#EFE7D2", "#B3201E", "mincho", "teko", "一枚、百八十グラム。", "180 grams of quiet"),
    ("loopalley", "Loop Alley Records", "ループ横丁レコード", "records", "#0F5E5A", "#FFC04D", "rocknroll", "bungee", "終わらない溝がある。", "Some grooves never end"),
    ("kaiten33", "33 Revolutions", "三十三回転堂", "records", "#C21807", "#FFF3D0", "dela", "teko", "中古盤、三万枚。", "Thirty thousand used records"),
    ("cassette0", "Midnight Cassette", "真夜中カセット", "records", "#3B0A63", "#5CFFD2", "dot", "monoton", "巻き戻して、もう一度。", "Rewind it once more"),

    ("fukurokoji", "Dead End Coffee", "珈琲 袋小路", "cafe", "#2A1A10", "#F0C58A", "mincho", "teko", "行き止まりに、いい香り。", "A good smell at the dead end"),
    ("dripmoon", "Drip Moon", "ドリップムーン", "cafe", "#101B3A", "#FFE9A8", "maru", "tiltneon", "月を一滴、深煎りで。", "One drop of moon, dark roast"),
    ("teidenchu", "Kissa Teidenchu", "喫茶 停電中", "cafe", "#16110A", "#FFB23E", "yusei", "teko", "ろうそくで飲む、深い一杯。", "Coffee by candlelight"),
    ("junihiki", "Twelve Cats", "猫カフェ 十二匹", "cafe", "#F2A7B8", "#4A1B2A", "maru", "bungee", "十三匹目は、あなた。", "You are the thirteenth"),
    ("bubblefrog", "Bubble Frog", "バブルフロッグ", "cafe", "#2E9E48", "#FFF9D8", "maru", "bungee", "もちもち、ゲコゲコ。", "Chewy, chewy, ribbit"),
    ("mizutama", "Crepe Mizutama", "クレープ水玉", "cafe", "#E83E86", "#FFF5B8", "potta", "bungee", "くるっと巻いて、雨宿り。", "Rolled up out of the rain"),
    ("cakekaminari", "Cake Kaminari", "ケーキかみなり", "cafe", "#FFF0C2", "#C2185B", "maru", "bungee", "甘さ、直撃。", "A direct hit of sweet"),
    ("matcharobot", "Matcha Robot", "抹茶ロボット", "cafe", "#3F7A2A", "#EFFFC9", "noto", "orbitron", "一分間に、百二十回。", "120 whisks a minute"),
    ("nemukezero", "Nemuke Zero Coffee", "眠気ゼロ珈琲", "cafe", "#D9261C", "#FFFFFF", "dela", "teko", "朝は、まだ来ない。", "Morning can wait"),
    ("gyorai", "Taiyaki Gyorai", "たい焼き魚雷", "cafe", "#A2551A", "#FFF1D0", "potta", "bungee", "しっぽまで、あんこ装填。", "Loaded with bean paste"),

    ("tsubomikoba", "Tsubomi Works", "つぼみ工場", "flowers", "#D93A70", "#FFF4F7", "maru", "rajdhani", "あした咲くものを、今日。", "Tomorrow's flowers, today"),
    ("fogflora", "Fog Flora", "フォグフローラ", "flowers", "#1F5B4A", "#FFC9DE", "mincho", "tiltneon", "霧にぬれた、朝の花。", "Flowers washed in fog"),
    ("hanajihanki", "Bouquet Machine", "花束自販機", "flowers", "#7A2BBF", "#FFE3F4", "noto", "orbitron", "ごめんねは、二十四時間。", "Say sorry at any hour"),
    ("hanadenwa", "Hana Denwa", "花電話", "flowers", "#E85C38", "#FFFBEA", "yusei", "rajdhani", "声のかわりに、花を。", "Flowers instead of words"),

    ("hotelamagiri", "Hotel Amagiri", "ホテル天霧", "hotel", "#0C1E3E", "#F3D9A0", "mincho", "monoton", "霧の上で、眠る。", "Sleep above the fog"),
    ("kumogakure", "Hotel Kumogakure", "ホテル雲隠れ", "hotel", "#2B2F55", "#BFE3FF", "mincho", "teko", "今夜は、誰にも見つからない。", "Nobody will find you tonight"),
    ("capsulemayu", "Capsule Mayu", "カプセル繭", "hotel", "#EDE7DA", "#2F6F73", "maru", "orbitron", "二時間から、羽化まで。", "Two hours or until you hatch"),
    ("passage9", "Hotel Passage 9", "ホテル・パサージュ9", "hotel", "#5A0F2E", "#FFCFE0", "mincho", "monoton", "九番目の扉。", "The ninth door"),
    ("marshmallow", "Hotel Marshmallow Planet", "ホテル・マシュマロプラネット", "hotel", "#D62A8C", "#BFF7FF", "maru", "tiltneon", "ふたりだけの、重力。", "Gravity for two"),
    ("hayaoki", "Business Hotel Hayaoki", "ビジネスホテル早起き", "hotel", "#0A6FB5", "#FFFFFF", "noto", "rajdhani", "朝食は、五時から。", "Breakfast from five"),

    ("amenouragawa", "Behind the Rain", "バー 雨の裏側", "bar", "#0B1424", "#7FD8FF", "mincho", "tiltneon", "濡れない席、あります。", "We have dry seats"),
    ("foxfuse", "Fox Fuse", "フォックスヒューズ", "bar", "#12060A", "#FF5B2E", "rocknroll", "tiltneon", "今夜、火花が散る。", "Sparks tonight"),
    ("takosumi", "Bar Takosumi", "バー 蛸墨", "bar", "#1A1230", "#E5A4FF", "mincho", "teko", "まっ黒なのに、すっきり。", "Pitch black, very clean"),
    ("whiskykanzume", "Canned Whisky", "ウイスキー缶詰", "bar", "#3A1F08", "#FFBF5E", "dela", "teko", "開けたら、戻れない。", "Once opened, no way back"),
    ("hoshikuzumama", "Snack Hoshikuzu Mama", "スナック星くずママ", "bar", "#5A1478", "#FFE76B", "yusei", "bungee", "ママの話は、長い。", "Mama tells long stories"),
    ("getsumen", "Snack Getsumen", "スナック月面", "bar", "#1C2440", "#FFF1A6", "rocknroll", "orbitron", "重力、六分の一。", "One sixth gravity"),
    ("shudengo", "After the Last Train", "バー終電後", "bar", "#101010", "#49E6A0", "dot", "orbitron", "始発まで、あと五時間。", "Five hours to the first train"),
    ("lowcloud", "Low Cloud", "ロークラウド", "bar", "#20263A", "#FF9DB8", "maru", "tiltneon", "低い雲、低い音。", "Low clouds, low notes"),
    ("ginandfog", "Gin & Fog", "ジンと霧", "bar", "#0F3B3F", "#C8FFF0", "mincho", "tiltneon", "一杯ごとに、霧が濃くなる。", "Thicker with every glass"),
    ("velvetvalve", "Velvet Valve", "ベルベットバルブ", "bar", "#4A0A1E", "#FFB45E", "rocknroll", "monoton", "真空管で鳴らす、夜。", "The night on vacuum tubes"),
    ("kasatate", "Kasatate", "立ち飲み 傘立て", "bar", "#0F4C81", "#FFE9A0", "yusei", "bungee", "傘も客も、立ったまま。", "Umbrellas and guests: standing"),

    ("karappo", "Karappo Parking", "からっぽパーキング", "parking", "#0B57C4", "#FFFFFF", "noto", "rajdhani", "空いてます。たぶん。", "Empty. Probably."),
    ("tomatte", "Tomatte Parking", "とまってパーキング", "parking", "#FFCC00", "#111111", "maru", "bungee", "三十分、二百円。", "200 yen for 30 minutes"),
    ("nekonohitai", "Neko no Hitai", "ねこのひたいパーキング", "parking", "#118A4E", "#FFFFFF", "maru", "bungee", "一台だけ、どうぞ。", "Room for exactly one"),

    ("gurugurudo", "Guruguru-do", "ぐるぐる堂ランドリー", "laundry", "#0E95BD", "#FFFFFF", "maru", "bungee", "まわる夜、まわる服。", "Nights spin, clothes spin"),
    ("sudsclub", "Suds Club", "サッズクラブ", "laundry", "#2C2C6C", "#9FF3FF", "rocknroll", "tiltneon", "泡のあいだに、一曲。", "One song per cycle"),
    ("hoshimono", "Hoshimono Laundry", "星ものランドリー", "laundry", "#14204A", "#FFF3A0", "maru", "rajdhani", "星空で、乾かします。", "Dried under the stars"),

    ("orbitsushi", "Orbit Sushi", "回転寿司オービット", "sushi", "#D4141C", "#FFFFFF", "dela", "orbitron", "一皿、地球一周。", "One plate, one orbit"),
    ("tsukinoshio", "Tsuki no Shio", "鮨 月の潮", "sushi", "#0E1E33", "#F2E4BE", "mincho", "teko", "満月の夜は、貝がいい。", "Shellfish on full moon nights"),
    ("magurodensha", "Maguro Densha", "まぐろ電車", "sushi", "#C4122F", "#FFE9E2", "potta", "bungee", "次は、大トロ、大トロ。", "Next stop: fatty tuna"),
    ("iwashigumo", "Iwashigumo", "立喰い寿司 いわし雲", "sushi", "#2D6A8F", "#FFFFFF", "yusei", "teko", "立って三分、いわし三貫。", "Three minutes, three sardines"),
    ("nemuridako", "Nemuri-dako", "寿司 眠り蛸", "sushi", "#8A2A5B", "#FFE3EE", "reggae", "teko", "やわらかいので、起こさないで。", "Do not wake it, it is tender"),
    ("wasabihakase", "Dr. Wasabi", "わさび博士", "sushi", "#4C8A25", "#FFFFFF", "rocknroll", "bungee", "涙の量、測ります。", "We measure your tears"),

    ("currykazan", "Curry Kazan", "カレー火山", "curry", "#D94A00", "#FFE23D", "potta", "bungee", "本日、噴火中。", "Erupting today"),
    ("spicedenpa", "Spice Denpa", "スパイス電波", "curry", "#E8B400", "#5A0F7A", "rocknroll", "orbitron", "受信したら、汗が出る。", "Receive it and sweat"),
    ("currynuma", "Curry Numa", "スープカレー沼", "curry", "#4A2B0A", "#FFC42E", "yusei", "bungee", "一度はまると、出られない。", "Once in, never out"),
    ("mokuyobi", "Thursday Curry", "木曜日のカレー", "curry", "#F5B82E", "#3A1A00", "maru", "rajdhani", "金曜日まで、待てない。", "Can't wait until Friday"),

    ("kaminokumo", "Kami no Kumo", "髪の雲", "beauty", "#EDEBF5", "#5B3FA0", "mincho", "rajdhani", "ふわり、雲になる。", "Light as a cloud"),
    ("nailkingyo", "Nail Kingyo", "ネイル金魚", "beauty", "#E8323F", "#FFF2E2", "maru", "tiltneon", "十匹の金魚、指先に。", "Ten goldfish at your fingertips"),
    ("matsugebus", "Lash Stop", "まつげバス停", "beauty", "#F7D9E6", "#C21E78", "maru", "bungee", "次の風まで、五分。", "Five minutes to the next breeze"),
    ("tsurun", "Este Tsurun", "エステつるん", "beauty", "#8FE3D4", "#0E4C4A", "maru", "rajdhani", "つるん、と新月。", "Smooth as a new moon"),
    ("salondefog", "Salon de Fog", "サロン・ド・フォグ", "beauty", "#2A2A33", "#FFD0C2", "mincho", "monoton", "輪郭は、少しぼかして。", "Blur the edges a little"),
    ("barberraiko", "Barber Raiko", "バーバー雷光", "beauty", "#111111", "#F5F5F5", "rocknroll", "bungee", "三分で、男前。", "Handsome in three minutes"),

    ("chuoshika", "Amagiri Central Dental", "天霧中央歯科", "dentist", "#FFFFFF", "#0A7EC2", "noto", "rajdhani", "夜九時まで診療", "Open until 9 p.m."),
    ("itakunaizo", "Elephant Dental", "いたくないゾウ歯科", "dentist", "#9AD7F5", "#1C3F8F", "maru", "bungee", "泣いても、だいじょうぶ。", "It is fine to cry"),
    ("hanojikan", "Tooth Time", "歯の時間デンタル", "dentist", "#E8FBF4", "#12806A", "maru", "rajdhani", "三分みがいて、三分話そう。", "Brush three, talk three"),
    ("kyoseishika", "Amagiri Orthodontics", "天霧矯正歯科", "dentist", "#F5F0FF", "#6B3FC9", "noto", "rajdhani", "まっすぐは、つくれる。", "Straight can be made"),

    ("yobiko", "Amagiri Prep School", "天霧予備校", "school", "#D8001B", "#FFFFFF", "dela", "teko", "合格は、霧の向こう。", "Success is beyond the fog"),
    ("kumonoue", "Above the Clouds English", "英会話くものうえ", "school", "#1B8FD0", "#FFFFFF", "maru", "bungee", "発音は、空気でおぼえる。", "Learn it from the air"),
    ("sorobanrocket", "Soroban Rocket", "そろばんロケット", "school", "#F08A00", "#20104A", "rocknroll", "bungee", "三、二、一、ご破算。", "Three, two, one, reset"),
    ("ichiyazuke", "Ichiyazuke Juku", "一夜漬け塾", "school", "#1A1A40", "#FFE94D", "yusei", "teko", "試験は、あした。", "The exam is tomorrow"),
    ("nejidojo", "Robot Dojo Neji", "ロボット道場ねじ", "school", "#354A5F", "#FF9F2E", "noto", "orbitron", "まず、礼。次に、配線。", "First bow, then wire"),
    ("shuchusen", "Manga School Shuchusen", "漫画学院 集中線", "school", "#FFFFFF", "#111111", "dela", "bungee", "線を引け、世界が集まる。", "Draw the lines"),

    ("amagiribank", "Amagiri Bank", "天霧銀行", "finance", "#0A4D3C", "#E8D48A", "mincho", "rajdhani", "霧の日も、確かな明日。", "A sure tomorrow in the fog"),
    ("loanmangetsu", "Full Moon Loan", "ローン満月", "finance", "#F7C600", "#1A1A1A", "dela", "teko", "返すのは、次の満月。", "Pay back at the next full moon"),
    ("kurokawatrust", "Kurokawa Trust", "黒川信託", "finance", "#0B0D12", "#E33B2E", "mincho", "orbitron", "未来は、管理できる。", "The future can be managed"),
    ("koganedanuki", "Pawn Kogane-danuki", "質 黄金狸", "finance", "#8C1111", "#FFD84A", "reggae", "teko", "思い出も、高く買います。", "We pay well for memories"),
    ("hokennokasa", "Rainy Day Insurance", "保険のかさ", "finance", "#3366CC", "#FFFFFF", "maru", "rajdhani", "降る前に、ひらこう。", "Open it before it rains"),

    ("inarivolt", "Inari Volt", "クラブ稲荷ボルト", "club", "#0A0A14", "#FF2B2B", "reggae", "orbitron", "鳥居をくぐれば、重低音。", "Through the gate, into the bass"),
    ("deepfog", "Deepfog", "ディープフォグ", "club", "#05060F", "#00F0FF", "noto", "orbitron", "視界、三メートル。", "Visibility three meters"),
    ("strobedera", "Strobe Temple", "ストロボ寺", "club", "#120018", "#FFF23A", "dela", "orbitron", "煩悩、一分間に百八拍。", "108 beats per minute"),
    ("zerohertz", "Zero Hertz", "ゼロヘルツ", "club", "#000000", "#B8FF2C", "dot", "orbitron", "聞こえないほど、低い。", "Too low to hear"),
    ("machineorchid", "Machine Orchid", "マシンオーキッド", "club", "#1A0524", "#FF5CE1", "rocknroll", "monoton", "鉄に咲く、夜の花。", "A night flower in steel"),
    ("disconamazu", "Disco Namazu", "ディスコなまず", "club", "#2B0F5E", "#FFB000", "potta", "monoton", "床が揺れたら、開店です。", "When the floor shakes, we are open"),

    ("onigawara", "Gym Onigawara", "ジム鬼瓦", "gym", "#101010", "#FF3B1F", "reggae", "bungee", "屋根より、重いものを持て。", "Lift more than a roof"),
    ("kinnikumansion", "Muscle Mansion", "筋肉マンション", "gym", "#FFDF00", "#C4001A", "dela", "bungee", "十階まで、全部階段。", "Ten floors, all stairs"),
    ("kiriboxing", "Fog Boxing Gym", "霧ボクシングジム", "gym", "#0E3A8C", "#FFFFFF", "dela", "teko", "見えないパンチ、教えます。", "The punch nobody sees"),
    ("ametoyoga", "Rain & Yoga", "雨とヨガ", "gym", "#CFE8E4", "#1D5A66", "maru", "tiltneon", "雨音に、合わせて吸う。", "Breathe with the rain"),

    ("yomisashi", "Yomisashi Books", "読みさし書店", "books", "#1F4E3D", "#F5E9C8", "mincho", "rajdhani", "続きは、あしたでいい。", "The rest can wait"),
    ("suiminbusoku", "Manga Suimin-busoku", "まんが睡眠不足", "books", "#E61E3E", "#FFF6D0", "potta", "bungee", "あと一巻だけ。", "Just one more volume"),
    ("amenochi", "Used Books Ame-nochi", "古本 雨のち", "books", "#5A4632", "#FFE7B8", "yusei", "teko", "湿った頁にも、物語。", "Damp pages, good stories"),
    ("tsundokutower", "Tsundoku Tower", "積読タワー", "books", "#0C2C5C", "#FFD166", "noto", "teko", "読まなくても、高くなる。", "It grows even if you don't read"),
    ("mangakissa26", "Manga Cafe 26:00", "まんが喫茶26時", "books", "#101438", "#45FFB5", "dot", "orbitron", "シャワー、毛布、三万冊。", "Showers, blankets, 30,000 books"),

    ("kuchibenidenki", "Lipstick Electric", "くちべに電気", "cosmetics", "#D1003A", "#FFE4EA", "maru", "tiltneon", "唇に、通電。", "Power up your lips"),
    ("amegloss", "Ame Gloss", "アメグロス", "cosmetics", "#EE5A95", "#FFFFFF", "maru", "tiltneon", "濡れた街より、つやつや。", "Shinier than wet streets"),
    ("hadanokiri", "Hada no Kiri", "肌の霧", "cosmetics", "#DDEBF2", "#2E5A78", "mincho", "rajdhani", "肌に、朝もやを。", "Morning mist for your skin"),
    ("plumstatic", "Plum Static", "プラムスタティック", "cosmetics", "#4B0B52", "#FFB0F2", "rocknroll", "monoton", "ふれたら、ぱちっ。", "Touch it and it sparks"),
    ("gekkaskin", "Gekka Skin", "月下スキン", "cosmetics", "#0F1330", "#E6ECFF", "mincho", "orbitron", "月あかりで、選ぶ色。", "Colors chosen by moonlight"),
    ("mirrorkoi", "Mirror Koi", "ミラーコイ", "cosmetics", "#E83A20", "#FFF3E0", "rocknroll", "tiltneon", "水面が、恋をする。", "The water falls in love"),

    ("denshobato", "Denshobato Mobile", "伝書鳩モバイル", "telecom", "#F06A00", "#FFFFFF", "maru", "bungee", "迷わず、届く。", "Never gets lost"),
    ("hellonine", "Hello Nine", "ハローナイン", "telecom", "#008F88", "#FFFFFF", "dela", "orbitron", "もしもし、未来ですか。", "Hello, is this the future?"),
    ("itodenwa", "Itodenwa", "いとでんわ", "telecom", "#D60074", "#FFFFFF", "maru", "rajdhani", "糸より細く、声より速く。", "Thinner than string"),
    ("tsuki10g", "Tsuki 10G", "ツキ10G", "telecom", "#0B0F3C", "#9DF7FF", "noto", "orbitron", "月まで、圏内。", "Coverage to the moon"),

    ("kaminarizero", "Kaminari Zero", "カミナリゼロ", "drink", "#FFE600", "#0A0A0A", "reggae", "bungee", "充電、三秒。", "Charged in three seconds"),
    ("kirishizuku", "Kirishizuku", "霧しずく", "drink", "#BFE9FF", "#0B4F8A", "mincho", "tiltneon", "霧から生まれた水。", "Water born from fog"),
    ("midnightmelon", "Midnight Melon", "ミッドナイトメロン", "drink", "#0E9A58", "#FFE6F4", "rocknroll", "tiltneon", "夜は、緑色。", "The night is green"),
    ("nekonotecha", "Neko no Te Tea", "猫の手茶", "drink", "#4F7F24", "#FFF7D6", "yusei", "bungee", "忙しい日に、猫の手を。", "For days you need a paw"),
    ("bakuonsoda", "Bakuon Soda", "爆音ソーダ", "drink", "#F0145E", "#FFF200", "dela", "bungee", "開けた瞬間、フェス。", "Open it and the show starts"),
    ("ankokublack", "Ankoku Black", "暗黒ブラック", "drink", "#070707", "#D8B26A", "dela", "teko", "無糖。無音。無敵。", "No sugar, no noise"),
    ("yuzushower", "Yuzu Shower", "ゆずシャワー", "drink", "#FFC400", "#1E6B2E", "maru", "bungee", "頭から、ゆず。", "Yuzu from head to toe"),

    ("kokugen", "Kokugen", "刻限", "watch", "#0A0A0A", "#E9D9A8", "mincho", "orbitron", "時は、待たせない。", "Never late again"),
    ("halfpastrain", "Half Past Rain", "雨すぎ三十分", "watch", "#1D2F4F", "#DCE9F5", "mincho", "rajdhani", "雨上がりを、正確に。", "The exact end of the rain"),
    ("cogandkoi", "Cog & Koi", "歯車と鯉", "watch", "#5C0F14", "#FFD9A0", "mincho", "teko", "ゆっくり泳ぐ、機械式。", "Mechanical, swimming slowly"),

    ("cinemaamagiri", "Cinema Amagiri", "シネマ天霧", "movie", "#A00020", "#FFE7A8", "dela", "monoton", "雨の日は、三本立て。", "Triple features when it rains"),
    ("lastumbrella", "The Last Umbrella", "最後の傘", "movie", "#0A1222", "#FF5A4F", "mincho", "teko", "雨は、あと百年やまない。", "A hundred more years of rain"),
    ("gorumaga", "Gorumaga", "霧獣ゴルマガ", "movie", "#140A0A", "#FF7A18", "reggae", "bungee", "霧が、吠えた。", "The fog roared"),
    ("kitsunenakanai", "Foxes Don't Cry", "狐は泣かない", "movie", "#101A2E", "#FFD0A0", "mincho", "teko", "嘘をついたのは、街だ。", "The city was the liar"),

    ("yobashirigp", "Yobashiri GP", "夜走りGP", "game", "#0B0033", "#FF2FD0", "dela", "orbitron", "信号は、全部青。", "All lights are green"),
    ("mechatanuki", "Mecha Tanuki Wars", "メカタヌキ大戦", "game", "#0E6BA8", "#FFD21F", "reggae", "bungee", "変形、合体、昼寝。", "Transform, combine, nap"),
    ("karaokedungeon", "Karaoke Dungeon", "カラオケダンジョン", "game", "#3D0F6B", "#FFE14F", "dot", "orbitron", "歌えば、扉がひらく。", "Sing to open the door"),
    ("onireset", "Oni Reset", "オニリセット", "game", "#0A0A0A", "#FF1744", "dela", "orbitron", "百回負けて、百一回目。", "Lose a hundred times, try again"),
    ("puzzleonsen", "Puzzle Onsen", "パズル温泉", "game", "#E87420", "#FFFDF0", "maru", "bungee", "そろえて、ととのう。", "Match three, feel at ease"),
    ("seventhlantern", "The Seventh Lantern", "七つめの灯籠", "game", "#0B1B2B", "#FFC45C", "mincho", "teko", "消せば、夜が終わる。", "Put it out and the night ends"),
)]
BY_ID = {b.id: b for b in BRANDS}

# The corporation behind the story. It isn't a shop, so it stays out of the list above.
KUROKAWA = Brand("kurokawa", "Kurokawa Dynamics", "黒川ダイナミクス", "corporation", "#0B0D12", "#E33B2E", "noto", "orbitron", "未来は、もう動いている。", "The future is already moving")

# What else is written on such a shop. Generic words, no brands. The first one works as a big vertical word on a sign.
WORDS = {
    "konbini": ("24時間営業", "おにぎり", "お弁当", "淹れたてコーヒー", "ATM", "コピー", "酒・たばこ", "宅配便受付"),
    "ramen": ("ラーメン", "らーめん", "つけ麺", "味噌", "醤油", "豚骨", "替玉無料", "餃子", "営業中", "大盛無料"),
    "izakaya": ("居酒屋", "やきとり", "生ビール", "飲み放題", "おでん", "日本酒", "串焼き", "宴会承ります", "もつ鍋", "刺身"),
    "arcade": ("ゲーム", "ゲームセンター", "プリントシール", "音ゲー", "クレーンゲーム", "メダル", "格ゲー"),
    "karaoke": ("カラオケ", "歌い放題", "朝まで営業", "全室防音", "学割", "飲み放題", "二十四時間"),
    "fashion": ("古着", "新作入荷", "セール", "婦人服", "紳士服", "洋服お直し", "試着できます", "冬物最終"),
    "sneakers": ("靴", "スニーカー", "限定", "入荷", "抽選販売", "靴修理"),
    "drugstore": ("薬", "くすり", "処方せん受付", "化粧品", "日用品", "免税", "激安"),
    "electronics": ("電器", "パソコン", "修理", "買取", "中古", "カメラ", "免税", "基板", "ジャンク品"),
    "records": ("レコード", "中古盤", "買取", "試聴できます", "CD", "カセット"),
    "cafe": ("喫茶", "珈琲", "純喫茶", "ケーキセット", "モーニング", "禁煙席", "電源あります", "甘味"),
    "flowers": ("花", "生花", "花束", "配達", "お祝い", "観葉植物"),
    "hotel": ("ホテル", "空室あり", "フロント2階", "ご宿泊", "ご休憩", "満室", "カプセルホテル"),
    "bar": ("BAR", "スナック", "酒", "ウイスキー", "カクテル", "会員制", "地下1階", "生演奏"),
    "parking": ("駐車場", "空車", "満車", "P", "24時間", "最大料金", "入口", "出庫注意"),
    "laundry": ("コインランドリー", "洗濯", "乾燥機", "24時間", "布団洗えます", "クリーニング"),
    "sushi": ("寿司", "鮨", "まぐろ", "旬のにぎり", "お持ち帰り", "板前募集", "時価"),
    "curry": ("カレー", "激辛", "辛さ十段階", "ナン食べ放題", "欧風", "スパイス"),
    "beauty": ("美容室", "ネイル", "まつげ", "エステ", "理容", "脱毛", "予約優先", "整体"),
    "dentist": ("歯科", "クリニック", "内科", "皮膚科", "審美歯科", "矯正", "急患受付", "眼科"),
    "school": ("進学塾", "英会話", "予備校", "無料体験", "合格", "パソコン教室", "入会金無料"),
    "finance": ("質", "ローン", "両替", "金・プラチナ", "高価買取", "ご融資", "無人契約機", "保険"),
    "club": ("CLUB", "入口は地下", "年齢確認", "今夜のDJ", "再入場不可", "ダンス"),
    "gym": ("ジム", "体験無料", "24時間", "ボクシング", "ヨガ", "サウナ"),
    "books": ("本", "まんが", "古本", "雑誌", "文庫", "立ち読み歓迎", "漫画喫茶", "完全個室"),
    "cosmetics": ("化粧品", "口紅", "新色", "無料診断", "お試し", "香水"),
    "telecom": ("携帯", "スマホ修理", "乗り換え", "のりかえ割", "即日", "充電できます"),
    "drink": ("飲みもの", "冷えてます", "新発売", "あたたかい", "つめたい", "微炭酸", "無糖"),
    "watch": ("時計", "電池交換", "修理", "機械式", "高級時計"),
    "movie": ("映画", "上映中", "本日最終", "レイトショー", "近日公開", "絶賛上映中"),
    "game": ("新作", "予約受付中", "今冬発売", "全国大会", "好評配信中"),
}

# Lines that run over the LED tickers and along the bottom of the big screens
TICKERS = (
    "天霧スクランブル　今夜も雨　降水確率100%",
    "黒川ダイナミクス　次世代都市システム「カゲロウ」　本日稼働",
    "天霧線は、ただいま平常どおり運転しています",
    "霧注意報　見通しの悪い交差点では、一度止まってください",
    "シネマ天霧　『霧獣ゴルマガ』　深夜二時の回　残席わずか",
    "お忘れ物の傘、本日四百十二本。駅前交番でお預かりしています",
    "電力ひっ迫のお知らせ　二十三時以降の節電にご協力ください",
    "迷子の伝書鳩を探しています　白、足環つき　名前はミント",
    "天霧商店街　年末大売り出し　十二月三十一日まで",
    "AMAGIRI NIGHT NEWS　Rain until morning, fog after 2 a.m.",
    "路上での呼び込みは条例で禁止されています　天霧商店会",
    "強風のため、屋上の看板にご注意ください",
)

# Longer texts for posters and screens: (big line, small line, English)
ADS = (
    ("雨は、味方だ。", "全店、傘の無料貸し出し中。", "The rain is on your side"),
    ("夜を、もう一杯。", "天霧の夜は、午前二時から。", "One more glass of night"),
    ("光る街へ、ようこそ。", "天霧商店会", "Welcome to the glow"),
    ("眠らないで、霧が出る。", "霧祭り　一月十日から", "Stay up, the fog is coming"),
    ("あなたの影、高く買います。", "影商店　天霧本店", "We buy shadows"),
    ("その靴で、雨を越えろ。", "パドルジャンプ　防水二号", "Jump the rain"),
    ("月まで、圏内。", "ツキ10G　はじまる。", "Coverage to the moon"),
    ("歌え。誰も聞いていない。", "絶叫ルーム　全室完全防音", "Sing. Nobody hears you"),
    ("消えない灯りを、つくる仕事。", "ネオン職人募集　経験不問", "Neon makers wanted"),
    ("充電、三秒。", "カミナリゼロ　新発売", "Charged in three seconds"),
    ("猫の手、貸します。", "猫の手茶　あたたかい", "Borrow a paw"),
    ("終電を、逃そう。", "まんが喫茶26時", "Miss your last train"),
)

# Where a long name breaks into lines. A line must not start with a small kana or a long-vowel mark, and words stay whole.
_BREAKS = """
よあけ|ストップ ランタン|24 ほたる|スタンド どしゃ|ぶり軒 龍の|くしゃみ 千鳥足|らーめん 真夜中|醤油 地獄|階段 狸の|寝言 二杯目|の嘘 けむり|番長 河童の|忘れもの
鬼の|昼寝 赤提灯|六号 海底|二丁目 夜鳴き|鶏 はしご|の上 長靴|酒場 ピクセル|銭湯 メガ|タヌキ コイン|レイン ズンズン|タウン クレーン|極楽 歌声|ロケット
カラオケ|のどぼとけ 絶叫|ルーム エコー|キャッスル シング|シング|フォグ カラオケ|午前二時 カスリ|ネオ フォグ|テーラー モス|ウィング クロウ|レス 百夜|百貨店
レイン|コート|倶楽部 藍色|問題 シルク|ロボット 靴下|銀行 ゼロ|スリーブ パドル|ジャンプ ソール|フォックス キックス|神社 ナイン|レース グリップ|ドリップ
くすりの|あめふらし ドラッグ|コメット 夜ふかし|薬局 メディ|もち ドラッグ|けろけろ でんき|クジラ ボルト|横丁 はんだごて|百貨 恐竜|電機 オーム|の庭 ねじと|はね
B面|の雨 ループ|横丁|レコード 三十三|回転堂 真夜中|カセット ドリップ|ムーン バブル|フロッグ クレープ|水玉 ケーキ|かみなり 抹茶|ロボット 眠気ゼロ|珈琲 たい焼き|魚雷
つぼみ|工場 フォグ|フローラ 花束|自販機 ホテル|天霧 ホテル|雲隠れ カプセル|繭 ホテル・|パサージュ9 ホテル・|マシュマロ|プラネット ビジネス|ホテル|早起き
フォックス|ヒューズ ウイスキー|缶詰 スナック|星くずママ スナック|月面 バー|終電後 ロー|クラウド ジンと|霧 ベルベット|バルブ からっぽ|パーキング とまって|パーキング
ねこのひたい|パーキング ぐるぐる堂|ランドリー サッズ|クラブ 星もの|ランドリー 回転寿司|オービット まぐろ|電車 わさび|博士 カレー|火山 スパイス|電波 スープ|カレー沼
木曜日の|カレー ネイル|金魚 まつげ|バス停 エステ|つるん サロン・|ド・フォグ バーバー|雷光 天霧中央|歯科 いたくない|ゾウ歯科 歯の時間|デンタル 天霧矯正|歯科
天霧|予備校 英会話|くものうえ そろばん|ロケット 一夜漬け|塾 ロボット|道場ねじ 天霧|銀行 ローン|満月 黒川|信託 保険の|かさ クラブ|稲荷ボルト ディープ|フォグ
ストロボ|寺 ゼロ|ヘルツ マシン|オーキッド ディスコ|なまず ジム|鬼瓦 筋肉|マンション 霧|ボクシング|ジム 雨と|ヨガ 読みさし|書店 まんが|睡眠不足 積読|タワー
まんが喫茶|26時 くちべに|電気 アメ|グロス プラム|スタティック 月下|スキン ミラー|コイ 伝書鳩|モバイル ハロー|ナイン いと|でんわ ツキ|10G カミナリ|ゼロ
ミッドナイト|メロン 爆音|ソーダ 暗黒|ブラック ゆず|シャワー 雨すぎ|三十分 歯車と|鯉 シネマ|天霧 最後|の傘 霧獣|ゴルマガ 狐は|泣かない 夜走り|GP メカタヌキ|大戦
カラオケ|ダンジョン オニ|リセット パズル|温泉 七つめの|灯籠 黒川|ダイナミクス
"""
BREAKS = {b.replace("|", ""): b.split("|") for b in _BREAKS.split()}


def lines(name):
    """A Japanese name as the lines it has on a square sign."""
    return [part for word in name.split() for part in BREAKS.get(word, [word])]


def of_kind(*kinds):
    return [b for b in BRANDS if b.kind in kinds]


def font(name):
    """The font file for a short name from FONT_FILES."""
    return str(FONTS / FONT_FILES[name])


def rgb(color):
    """'#RRGGBB' as three sRGB numbers from 0 to 1"""
    return tuple(int(color[i:i + 2], 16) / 255 for i in (1, 3, 5))


def linear(color):
    """'#RRGGBB' as the linear color that Unreal's lights and vertex colors need"""
    return tuple(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in rgb(color))


def main():
    from fontTools.ttLib import TTFont

    letters = {name: set(TTFont(font(name)).getBestCmap()) for name in FONT_FILES}
    assert len(BY_ID) == len(BRANDS) and len({b.latin for b in BRANDS}) == len(BRANDS) and len({b.japanese for b in BRANDS}) == len(BRANDS), "a name is there twice"
    assert set(b.kind for b in BRANDS) == set(KINDS) == set(WORDS), "kinds don't match"
    for b in BRANDS + [KUROKAWA]:
        for text, name in ((b.japanese, b.font), (b.latin, b.latin_font), (b.slogan, "noto"), (b.english, "rajdhani")):
            missing = [c for c in text if ord(c) not in letters[name] and c not in " 　"]
            if missing:
                print(f"{b.id}: {name} has no {missing} for {text}")
    for text in [w for words in WORDS.values() for w in words] + list(TICKERS) + [t for ad in ADS for t in ad[:2]]:
        missing = [c for c in text if ord(c) not in letters["noto"] and c not in " 　"]
        if missing:
            print("noto has no", missing, "for", text)
    for b in BRANDS:
        if max(map(len, lines(b.japanese))) > 6:
            print("no line break in", b.japanese)
    print(len(BRANDS), "brands:", ", ".join(f"{k} {len(of_kind(k))}" for k in KINDS))


if __name__ == "__main__":
    main()
