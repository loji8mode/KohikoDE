#!/usr/bin/env python3
"""Generate assets/emoji/emoji.tsv from official Unicode 16.0 + CLDR EN/UK data.

Sources (Unicode-3.0 License):
  - https://unicode.org/Public/emoji/16.0/emoji-test.txt
  - https://raw.githubusercontent.com/unicode-org/cldr/main/common/annotations/{en,uk}.xml
  - https://raw.githubusercontent.com/unicode-org/cldr/main/common/annotationsDerived/{en,uk}.xml

Categories:
  1  Smileys & people   (😀)
  2  Animals & nature   (🐱)
  3  Food & drink       (🍕)
  4  Activities         (⚽)
  5  Travel & places    (🚀)
  6  Objects            (💡)
  7  Hearts & symbols   (❤️)
  8  Flags              (🇺🇦)
  9  Kaomoji & text     (:3)
  10 Unicode symbols    (Ω)

Output TSV columns (no header, UTF-8):
  cat <TAB> text <TAB> en_name <TAB> en_keywords <TAB> uk_name <TAB> uk_keywords
"""

from __future__ import annotations

import pathlib
import re
import sys
import urllib.request
import xml.etree.ElementTree as ET

EMOJI_TEST_URL = "https://unicode.org/Public/emoji/16.0/emoji-test.txt"
CLDR_URLS = {
    "en_base": "https://raw.githubusercontent.com/unicode-org/cldr/main/common/annotations/en.xml",
    "uk_base": "https://raw.githubusercontent.com/unicode-org/cldr/main/common/annotations/uk.xml",
    "en_derived": "https://raw.githubusercontent.com/unicode-org/cldr/main/common/annotationsDerived/en.xml",
    "uk_derived": "https://raw.githubusercontent.com/unicode-org/cldr/main/common/annotationsDerived/uk.xml",
}

HEART_SUBGROUPS = {"heart", "emotion"}
SKIN_TONE_MODIFIERS = frozenset(range(0x1F3FB, 0x1F400))


def has_skin_tone(text: str) -> bool:
    return any(ord(ch) in SKIN_TONE_MODIFIERS for ch in text)


def fetch(url: str) -> str:
    req = urllib.request.Request(url, headers={"User-Agent": "KohikoDE-EmojiGen/1.1"})
    with urllib.request.urlopen(req, timeout=45) as resp:
        return resp.read().decode("utf-8")


def clean_field(value: str) -> str:
    return re.sub(r"[\t\r\n]+", " ", value).strip()


def parse_cldr(xml_text: str) -> tuple[dict[str, str], dict[str, str]]:
    names: dict[str, str] = {}
    keywords: dict[str, str] = {}
    root = ET.fromstring(xml_text)
    for elem in root.findall(".//annotation"):
        cp = elem.attrib.get("cp")
        text = (elem.text or "").strip()
        if not cp or not text:
            continue
        if elem.attrib.get("type") == "tts":
            names[cp] = clean_field(text)
        else:
            kws = [k.strip() for k in text.split("|") if k.strip()]
            keywords[cp] = clean_field(" ".join(kws))
    return names, keywords


def lookup_cldr(
    emoji: str,
    names: dict[str, str],
    keywords: dict[str, str],
) -> tuple[str, str]:
    # Try exact, then without FE0F variation selectors (CLDR keys often omit FE0F).
    stripped = emoji.replace("\ufe0f", "")
    name = names.get(emoji) or names.get(stripped) or ""
    kw = keywords.get(emoji) or keywords.get(stripped) or ""
    return name, kw


def map_category(group: str, subgroup: str) -> int:
    if group == "Smileys & Emotion":
        return 7 if subgroup in HEART_SUBGROUPS else 1
    if group == "People & Body":
        return 1
    if group == "Animals & Nature":
        return 2
    if group == "Food & Drink":
        return 3
    if group == "Activities":
        return 4
    if group == "Travel & Places":
        return 5
    if group == "Objects":
        return 6
    if group == "Symbols":
        return 7
    if group == "Flags":
        return 8
    return 7


# (text, en_name, en_keywords, uk_name, uk_keywords)
KAOMOJI_ENTRIES: list[tuple[str, str, str, str, str]] = [
    # Classic text emoticons
    (":)", "smile", "happy emoticon classic", "усмішка", "радість смайл класика"),
    (":-)", "smile", "happy emoticon classic", "усмішка", "радість смайл"),
    (":D", "grin", "happy laugh big smile", "широка усмішка", "сміх радість"),
    ("xD", "laughing", "xd lol funny rofl", "сміх до сліз", "ржу весело смішно"),
    ("XD", "big laugh", "xd lol funny rofl", "гучний сміх", "ржу весело смішно"),
    (":P", "tongue out", "playful silly blep", "показує язик", "жарт грайливо"),
    (":-P", "tongue out", "playful silly", "показує язик", "жарт пустотливий"),
    (":p", "tongue out", "playful silly", "язик", "жарт пустощі"),
    (";P", "wink tongue", "flirt playful", "підморгування з язиком", "жарт флірт"),
    (":3", "cat face", "cute uwu smile", "котяча мордочка", "мило няшно усмішка"),
    (";-)", "wink", "flirt playful", "підморгування", "флірт жарт"),
    (";)", "wink", "flirt playful", "підморгування", "флірт жарт"),
    (":(", "sad", "frown unhappy", "сум", "сумно засмучений"),
    (":-(", "sad", "frown unhappy", "сум", "сумно"),
    (":'(", "crying", "tear sad", "плач", "сльози сумно"),
    (":O", "surprised", "wow gasp shock", "здивування", "ого шок"),
    (":o", "surprised", "wow gasp", "здивування", "ого"),
    (":|", "neutral", "meh blank", "нейтрально", "байдуже покерфейс"),
    (":/", "unsure", "skeptical hmm", "сумнів", "непевно скептично"),
    (":\\", "unsure", "awkward hmm", "зніяковіння", "сумнів"),
    (">:)", "mischievous", "evil grin smirk", "хитра усмішка", "підступно"),
    (">:(", "angry", "mad frown", "злість", "сердитий гнів"),
    ("O_o", "confused", "raised eyebrow weird", "збентеження", "дивно нерозуміння"),
    ("o_O", "confused", "surprised weird", "здивований", "дивно"),
    ("-_-", "unimpressed", "tired sleepy deadpan", "байдужість", "втомлений серйозно"),
    ("^_^", "happy eyes", "joyful cute smile", "щасливі очі", "радість мило"),
    ("^.^", "cute smile", "happy cheerful", "мила усмішка", "радісно"),
    ("<3", "heart", "love affection", "сердечко", "кохання любов"),
    ("</3", "broken heart", "sad heartbreak", "розбите серце", "сум біль"),
    ("=^.^=", "kitty", "cat cute meow", "котик", "кіт мило няв"),
    ("T_T", "crying", "tears sad sobbing", "ридання", "сльози сум плач"),
    (";_;", "tears", "sad crying", "плаче", "сльози сумно"),
    ("uwu", "uwu", "cute cozy soft", "уву", "мило ніжно"),
    ("owo", "owo", "curious cute notice", "ово", "цікаво мило"),
    # Joyful & excited kaomoji
    ("(≧▽≦)", "overjoyed", "happy excited yay", "у захваті", "радість щастя ура"),
    ("(＾▽＾)", "happy smile", "joy cheerful", "щаслива усмішка", "радісно весело"),
    ("(◕‿◕)", "cute happy", "sweet smile", "милий", "усмішка щасливо"),
    ("(✿◠‿◠)", "flower smile", "sweet cute gentle", "квіткова усмішка", "мило ніжно"),
    ("(づ｡◕‿‿◕｡)づ", "big hug", "cuddle love warm", "міцні обійми", "обіймаю тепло любов"),
    ("╰(*°▽°*)╯", "celebrate", "hurray excited joy", "святкування", "ура радість щастя"),
    ("ヽ(>∀<☆)ノ", "cheering", "excited star happy", "радіє", "захват ура"),
    ("(★^O^★)", "starry joy", "amazing excited", "зіркова радість", "супер захват"),
    ("(●´∀｀●)", "bliss", "content cozy warm", "блаженство", "затишно задоволений"),
    ("(*^‿^*)", "smiling warmly", "friendly glad", "тепла усмішка", "привітно радий"),
    ("(o^▽^o)", "cheerful", "happy glad", "веселий", "радість усмішка"),
    ("(¬‿¬)", "smirk", "sly playful", "лукава усмішка", "хитро"),
    ("( ͡° ͜ʖ ͡°)", "lenny face", "mischievous smirk meme", "хітрюга", "мем підморгування"),
    ("( •̀ ω •́ )✧", "confident", "determined sparkle", "впевнений", "рішучий блиск"),
    ("٩(◕‿◕｡)۶", "yay hands up", "happy celebrate", "ура руки вгору", "радість"),
    ("(*≧ω≦)", "squee", "excited cute", "писк радості", "мило захват"),
    ("(☆▽☆)", "amazed", "sparkle eyes wow", "вражений", "захват очі зорі"),
    ("(っ´ω`c)", "cozy", "comfy warm", "затишно", "тепло мило"),
    ("(≧◡≦)", "pleased", "happy satisfied", "задоволений", "радість"),
    ("(⌒‿⌒)", "gentle smile", "kind calm", "лагідна усмішка", "спокійно"),
    ("＼(＾▽＾)／", "hurray", "welcome cheer", "привіт ура", "радість вітання"),
    ("(ﾉ◕ヮ◕)ﾉ*:･ﾟ✧", "magic sparkles", "wizard happy cast", "магія іскри", "чари радість"),
    # Love & affection
    ("(♡˙︶˙♡)", "in love", "heart blush cute", "закоханий", "серце любов мило"),
    ("(づ￣ ³￣)づ", "kiss hug", "muah love", "поцілунок обійми", "любов цьом"),
    ("(´ε｀ )♡", "sending kiss", "love heart", "повітряний поцілунок", "сердечко любов"),
    ("(*˘︶˘*).｡.:*♡", "peaceful love", "dreamy heart", "ніжна любов", "мрійливо серце"),
    ("(⁄ ⁄•⁄ω⁄•⁄ ⁄)", "shy blush", "embarrassed cute", "сором'язливий", "рум'янець мило"),
    ("(〃▽〃)", "blushing", "shy happy", "почервонів", "сором'язливо радісно"),
    ("♡( ◡‿◡ )", "sweet heart", "warm love", "ніжне серце", "любов тепло"),
    # Sad, crying & apologetic
    ("(╥﹏╥)", "sobbing", "crying tears sad", "гірко плаче", "сльози ридання сум"),
    ("(ಥ﹏ಥ)", "holding tears", "emotional sad", "ледь стримує сльози", "сум розчулений"),
    ("(っ˘̩╭╮˘̩)っ", "need hug", "sad comfort", "хоче обіймів", "сумно втішити"),
    ("(｡•́︿•̀｡)", "pout sad", "sorry disappointed", "засмучений", "сум образа"),
    ("(っ- ‸ – ς)", "tired sad", "down exhausted", "втомлений сум", "пригнічений"),
    ("(ノ_<。)", "ouch cry", "hurt sad", "ой боляче", "плач сум"),
    ("(；一_一)", "awkward sweat", "skeptical sigh", "незручно", "скептично зітхання"),
    ("(´･_･`)", "worried", "nervous uneasy", "схвильований", "тривожно"),
    ("(；′⌒`)", "disappointed", "sigh sad", "розчарований", "сум"),
    ("m(_ _)m", "bow sorry", "apology please respect", "уклін вибачення", "прошу повага"),
    ("(＞人＜;)", "begging sorry", "please apologize", "благає вибач", "пробач"),
    # Shrug, confusion & thinking
    ("¯\\_(ツ)_/¯", "shrug", "idk dunno whatever", "знизує плечима", "не знаю хз байдуже"),
    ("(・_・;)", "nervous", "sweat unsure", "нервує", "непевно піт"),
    ("(⊙_⊙)?", "shocked question", "what confused", "що за здивування", "питання шок"),
    ("(￣ヘ￣)", "hmph", "grumpy annoyed", "хм невдоволений", "сердитий"),
    ("(¬_¬ )", "side eye", "doubt annoyed", "косий погляд", "сумнів роздратування"),
    ("(・_・)ノ", "wave hello", "hi greeting", "привіт помахав", "вітання"),
    ("(o_O) ?", "huh", "confused question", "га нерозуміння", "питання"),
    ("(；￣Д￣)", "flabbergasted", "shocked wait what", "ошелешений", "шок що"),
    ("(⊙＿⊙')", "stunned", "speechless surprise", "приголомшений", "шок"),
    ("( `_ゝ´)", "skeptical", "suspicious stare", "скептично", "підозра"),
    ("Hmm... (︶︹︺)", "thinking hard", "ponder hmm", "задумався", "думки"),
    # Angry, table flip & chaos
    ("(╯°□°）╯︵ ┻━┻", "flip table", "rage angry meme", "перевертає стіл", "злість гнів мем"),
    ("┻━┻ ︵ヽ(`Д´)ﾉ︵ ┻━┻", "double table flip", "extreme rage", "подвійний гнів", "перевернути столи"),
    ("┬─┬ ノ( ゜-゜ノ)", "put table back", "calm down fix", "повертає стіл", "спокійно назад"),
    ("(ಠ_ಠ)", "look of disapproval", "stare judging", "несхвальний погляд", "суворо мем"),
    ("(╬ Ò﹏Ó)", "furious", "angry mad vein", "лютий", "злість гнів"),
    ("(＃`Д´)", "yelling", "angry shout", "кричить", "злість крик"),
    ("(凸ಠ益ಠ)凸", "rage fight", "mad angry", "люта злість", "гнів"),
    ("(ง'̀-'́)ง", "fight me", "ready boxing punch", "до бою", "бійка кулаки"),
    ("ヽ(ಠ_ಠ)ノ", "why though", "exasperated hands", "ну навіщо", "розпач"),
    ("(-`_´-)", "grumpy", "annoyed mad", "буркотливий", "злий"),
    # Animals & cute creatures
    ("ʕ•ᴥ•ʔ", "bear", "cute animal kawaii", "ведмедик", "тварина мило"),
    ("ʕっ•ᴥ•ʔっ", "bear hug", "cuddle cozy", "обійми ведмедика", "обіймаю"),
    ("(=^･ω･^=)", "cat", "kitty meow cute", "котик", "кіт няв мило"),
    ("(=①ω①=)", "big eye cat", "kitty cute", "котик очиці", "кіт мило"),
    ("(^=◕ᴥ◕=^)", "happy cat", "kitty cute", "веселий котик", "кіт"),
    ("(=^-ω-^=)", "sleepy cat", "kitty nap", "сонний котик", "кіт сон"),
    ("(U・x・U)", "puppy dog", "woof cute", "песик", "собака мило"),
    ("(・(ｪ)・)", "teddy bear", "small bear", "ведмідь", "мило"),
    ("(・Θ・)", "bird", "chick tweet", "пташка", "цінь"),
    ("(*^o^)／＼(^-^*)", "high five", "friends teamwork", "дай п'ять", "друзі"),
    ("(ノ・ω・)ノ", "cat paws", "happy wave", "лапки вгору", "котик ура"),
    ("ヽ(=^･ω･^=)丿", "cat cheer", "kitty happy", "котик радіє", "кіт ура"),
    ("<コ:彡", "squid", "ocean cute", "кальмар", "море"),
    ("°˖✧◝(⁰▿⁰)◜✧˖°", "sparkle joy", "radiant happy", "сяюча радість", "блиск щастя"),
    # Cool, sleepy, action & greetings
    ("( •_•)>⌐■-■", "deal with it", "sunglasses cool", "крутий окуляри", "стильно"),
    ("(⌐■_■)", "sunglasses", "cool swag", "окуляри", "крутий стильно"),
    ("( -_-)旦~", "drinking tea", "calm coffee break", "п'є чай", "кава відпочинок"),
    ("(っ˘ڡ˘ς)", "yummy", "delicious tasty", "смакота", "смачно ням"),
    ("(¬‿¬)b", "thumbs up", "nice cool", "клас", "круто схвально"),
    ("(´∀`)b", "good job", "approve thumbs up", "молодець", "клас добре"),
    ("(~‾▿‾)~", "dancing", "vibe groove", "танцює", "танець вайб"),
    ("♪ヽ( ⌒o⌒)人(⌒-⌒ )v ♪", "singing together", "music friends", "співають разом", "музика"),
    ("(つ≧▽≦)つ", "running hug", "excited cuddle", "біжить обіймати", "обійми радість"),
    ("(つ▀¯▀)つ", "cool hug", "chill vibe", "спокійні обійми", "вайб"),
    ("(－_－) zzZ", "sleeping", "tired nap night", "спить", "сон втома"),
    ("(￣o￣) . z Z", "dozing off", "sleepy yawn", "дрімає", "сон позіхання"),
    ("o(*^▽^*)o", "excited wave", "happy hello", "радісний привіт", "вітання"),
    ("(o´▽`o)ﾉ", "hello wave", "greeting hi", "привіт", "вітання помахав"),
    ("(￣^￣)ゞ", "salute", "yes sir respect", "віддає честь", "салют єсть"),
    ("┌( ಠ_ಠ)┘", "walking away", "nope exit", "пішов звідси", "бувай"),
    ("d(⌒ー⌒)", "great", "ok approve", "чудово", "супер ок"),
    ("( •_•)σ", "pointing", "look you there", "вказує", "дивись ти"),
    ("＼(〇_ｏ)／", "shocked hands", "omg surprise", "ого шок", "здивування"),
    ("୧((#Φ益Φ#))୨", "power up rage", "angry fire", "лють", "злість енергія"),
]

# (text, en_name, en_keywords, uk_name, uk_keywords)
SYMBOL_ENTRIES: list[tuple[str, str, str, str, str]] = [
    # Greek letters (Ω prominent!)
    ("Ω", "omega", "greek ohm resistance unit", "омега", "грецька ом опір"),
    ("ω", "omega lowercase", "greek angular frequency", "мала омега", "грецька частота"),
    ("α", "alpha", "greek angle first", "альфа", "грецька кут"),
    ("β", "beta", "greek test second", "бета", "грецька тест"),
    ("γ", "gamma", "greek radiation", "гамма", "грецька"),
    ("Δ", "delta uppercase", "greek change difference triangle", "дельта", "зміна різниця трикутник"),
    ("δ", "delta", "greek small change", "мала дельта", "зміна"),
    ("ε", "epsilon", "greek small", "епсілон", "грецька"),
    ("θ", "theta", "greek angle", "тета", "кут грецька"),
    ("λ", "lambda", "greek wavelength anonymous function", "лямбда", "довжина хвилі функція"),
    ("μ", "mu micro", "greek prefix micron", "мю мікро", "мікрон префікс"),
    ("π", "pi", "greek math circle constant", "пі", "математика коло константа"),
    ("ρ", "rho", "greek density", "ро", "густина"),
    ("Σ", "sigma uppercase", "greek sum summation math", "сігма сума", "математика підсумок"),
    ("σ", "sigma", "greek standard deviation", "мала сігма", "відхилення"),
    ("τ", "tau", "greek torque time", "тау", "грецька"),
    ("φ", "phi", "greek golden ratio angle", "фі", "золотий перетин кут"),
    ("ψ", "psi", "greek wave function", "псі", "хвильова функція"),
    ("χ", "chi", "greek math", "хі", "грецька"),
    ("ξ", "xi", "greek math", "ксі", "грецька"),
    ("ζ", "zeta", "greek riemann", "дзета", "грецька"),
    ("η", "eta", "greek efficiency", "ета", "ккд грецька"),
    ("Φ", "phi uppercase", "greek magnetic flux", "велика фі", "потік"),
    ("Ψ", "psi uppercase", "greek quantum", "велика псі", "квантова"),
    ("Π", "pi uppercase", "greek product math", "велика пі добуток", "математика"),
    ("Λ", "lambda uppercase", "greek", "велика лямбда", "грецька"),
    ("Γ", "gamma uppercase", "greek function", "велика гамма", "грецька"),
    ("Θ", "theta uppercase", "greek complexity", "велика тета", "складність"),
    # Mathematical operators
    ("±", "plus-minus", "math tolerance error", "плюс-мінус", "математика похибка"),
    ("∓", "minus-plus", "math operator", "мінус-плюс", "математика"),
    ("×", "multiplication", "times multiply cross", "множення", "помножити хрестик"),
    ("÷", "division", "divide math", "ділення", "поділити математика"),
    ("≠", "not equal", "inequality math", "не дорівнює", "нерівність математика"),
    ("≈", "approximately equal", "almost roughly math", "приблизно дорівнює", "майже"),
    ("≡", "identical", "equivalent congruent math", "тотожно дорівнює", "еквівалентно"),
    ("≢", "not identical", "not equivalent", "не тотожно", "нерівність"),
    ("≤", "less than or equal", "math inequality", "менше або дорівнює", "нерівність"),
    ("≥", "greater than or equal", "math inequality", "більше або дорівнює", "нерівність"),
    ("≪", "much less than", "math", "значно менше", "математика"),
    ("≫", "much greater than", "math", "значно більше", "математика"),
    ("∞", "infinity", "forever endless math", "нескінченність", "безкінечність математика"),
    ("√", "square root", "radical math", "квадратний корінь", "радикал математика"),
    ("∛", "cube root", "radical math", "кубічний корінь", "математика"),
    ("∑", "summation", "sum sigma math", "сума", "підсумок математика"),
    ("∏", "product", "multiply math", "добуток", "математика"),
    ("∫", "integral", "calculus math", "інтеграл", "математика"),
    ("∬", "double integral", "calculus math", "подвійний інтеграл", "математика"),
    ("∮", "contour integral", "calculus math", "контурний інтеграл", "математика"),
    ("∂", "partial derivative", "calculus math", "частинна похідна", "математика"),
    ("∇", "nabla gradient", "del vector calculus", "набла градієнт", "вектор"),
    ("∆", "increment", "delta triangle change", "приріст дельта", "зміна"),
    ("∀", "for all", "universal quantifier logic", "для всіх", "логіка квантор"),
    ("∃", "there exists", "existential quantifier logic", "існує", "логіка квантор"),
    ("∄", "does not exist", "logic", "не існує", "логіка"),
    ("∈", "element of", "belongs to set math", "належить", "множина елемент"),
    ("∉", "not element of", "set math", "не належить", "множина"),
    ("⊂", "subset", "set math", "підмножина", "множина"),
    ("⊃", "superset", "set math", "надмножина", "множина"),
    ("⊆", "subset or equal", "set math", "підмножина або рівна", "множина"),
    ("⊇", "superset or equal", "set math", "надмножина або рівна", "множина"),
    ("∪", "union", "set math", "об'єднання", "множина"),
    ("∩", "intersection", "set math", "перетин", "множина"),
    ("∅", "empty set", "null void math", "порожня множина", "нічого нуль"),
    ("∴", "therefore", "logic proof", "отже", "логіка доведення"),
    ("∵", "because", "logic proof", "тому що", "логіка"),
    ("∝", "proportional to", "math", "пропорційно", "математика"),
    ("∠", "angle", "geometry math", "кут", "геометрія"),
    ("⊥", "perpendicular", "orthogonal geometry", "перпендикулярно", "геометрія"),
    ("∥", "parallel", "geometry", "паралельно", "геометрія"),
    ("°", "degree", "temperature angle unit", "градус", "температура кут"),
    ("′", "prime minute", "feet arcminute derivative", "штрих хвилина", "похідна"),
    ("″", "double prime second", "inch arcsecond", "подвійний штрих секунда", "дюйм"),
    ("‰", "per mille", "thousandth percent", "проміле", "тисячна відсоток"),
    ("‱", "basis point", "ten thousandth", "базисний пункт", "частка"),
    ("¬", "logical not", "negation bool", "логічне не", "заперечення"),
    ("∧", "logical and", "conjunction", "логічне і", "кон'юнкція"),
    ("∨", "logical or", "disjunction", "логічне або", "диз'юнкція"),
    ("⊕", "xor direct sum", "exclusive or circle plus", "виключне або", "математика"),
    ("⊗", "tensor product", "circle times", "тензорний добуток", "математика"),
    ("⋅", "dot operator", "multiply bullet", "крапка множення", "математика"),
    ("⋯", "midline ellipsis", "math dots", "трикрапка по центру", "математика"),
    ("⋮", "vertical ellipsis", "dots", "вертикальна трикрапка", "крапки"),
    ("ℕ", "natural numbers", "set math", "натуральні числа", "множина"),
    ("ℤ", "integers", "set math", "цілі числа", "множина"),
    ("ℚ", "rational numbers", "set math", "раціональні числа", "множина"),
    ("ℝ", "real numbers", "set math", "дійсні числа", "множина"),
    ("ℂ", "complex numbers", "set math", "комплексні числа", "множина"),
    ("½", "one half", "fraction 1/2", "одна друга", "половина дріб"),
    ("⅓", "one third", "fraction 1/3", "одна третина", "дріб"),
    ("⅔", "two thirds", "fraction 2/3", "дві третини", "дріб"),
    ("¼", "one quarter", "fraction 1/4", "чверть", "одна четверта дріб"),
    ("¾", "three quarters", "fraction 3/4", "три чверті", "дріб"),
    ("⅕", "one fifth", "fraction 1/5", "одна п'ята", "дріб"),
    ("⅛", "one eighth", "fraction 1/8", "одна восьма", "дріб"),
    ("⁰", "superscript 0", "power zero", "степінь 0", "верхній індекс"),
    ("¹", "superscript 1", "power one", "степінь 1", "верхній індекс"),
    ("²", "superscript 2", "squared power two", "квадрат степінь 2", "верхній індекс"),
    ("³", "superscript 3", "cubed power three", "куб степінь 3", "верхній індекс"),
    ("⁴", "superscript 4", "power four", "степінь 4", "верхній індекс"),
    ("ⁿ", "superscript n", "power n", "степінь n", "верхній індекс"),
    ("ᵢ", "subscript i", "index i", "нижній індекс i", "математика"),
    ("₀", "subscript 0", "index zero", "нижній індекс 0", "математика"),
    ("₁", "subscript 1", "index one", "нижній індекс 1", "математика"),
    ("₂", "subscript 2", "index two h2o", "нижній індекс 2", "хімія"),
    # Arrows
    ("←", "left arrow", "west back", "стрілка вліво", "ліворуч назад"),
    ("→", "right arrow", "east forward next", "стрілка вправо", "праворуч далі"),
    ("↑", "up arrow", "north", "стрілка вгору", "вгору"),
    ("↓", "down arrow", "south", "стрілка вниз", "вниз"),
    ("↔", "left right arrow", "bidirectional", "двостороння стрілка", "вліво вправо"),
    ("↕", "up down arrow", "vertical", "вертикальна стрілка", "вгору вниз"),
    ("↖", "north west arrow", "up left diagonal", "вгору вліво", "діагональ стрілка"),
    ("↗", "north east arrow", "up right diagonal", "вгору вправо", "діагональ стрілка"),
    ("↘", "south east arrow", "down right diagonal", "вниз вправо", "діагональ стрілка"),
    ("↙", "south west arrow", "down left diagonal", "вниз вліво", "діагональ стрілка"),
    ("⇐", "double left arrow", "implied by", "подвійна вліво", "стрілка"),
    ("⇒", "implies double right", "arrow logic then", "слідує подвійна вправо", "логіка"),
    ("⇑", "double up arrow", "arrow", "подвійна вгору", "стрілка"),
    ("⇓", "double down arrow", "arrow", "подвійна вниз", "стрілка"),
    ("⇔", "if and only if", "iff equivalent logic", "тоді і лише тоді", "еквівалентність"),
    ("⇄", "right over left arrows", "swap exchange", "обмін стрілки", "перемикання"),
    ("⇅", "up down arrows", "sort swap", "вгору і вниз", "сортування"),
    ("↩", "return arrow", "left hook undo", "повернення назад", "відміна enter"),
    ("↪", "forward hook arrow", "right hook redo", "пересилання вперед", "стрілка"),
    ("↵", "enter return", "newline carriage", "новий рядок enter", "повернення"),
    ("↺", "counterclockwise", "undo rotate left", "проти годинникової", "відміна оберт"),
    ("↻", "clockwise", "redo reload rotate", "за годинниковою", "оновити оберт"),
    ("➜", "heavy right arrow", "pointer next", "жирна стрілка вправо", "далі"),
    ("➤", "arrow head", "pointer play send", "вказівник трикутник", "надіслати"),
    ("⟶", "long right arrow", "maps to", "довга стрілка вправо", "відображення"),
    ("⟵", "long left arrow", "arrow", "довга стрілка вліво", "стрілка"),
    ("⟷", "long double arrow", "bidirectional", "довга двостороння", "стрілка"),
    ("↦", "maps to", "function math", "відображається в", "функція математика"),
    ("⇥", "tab right", "indent bar", "табуляція вправо", "відступ"),
    ("⇤", "tab left", "shift tab", "табуляція вліво", "відступ"),
    # Currency (₴ prominent!)
    ("₴", "hryvnia", "ukraine uah currency money", "гривня", "україна валюта гроші"),
    ("$", "dollar", "usd currency money", "долар", "валюта гроші"),
    ("€", "euro", "eur currency money", "євро", "валюта гроші"),
    ("£", "pound", "gbp sterling currency", "фунт", "валюта гроші"),
    ("¥", "yen yuan", "jpy cny currency", "єна юань", "валюта гроші"),
    ("₿", "bitcoin", "btc crypto currency", "біткоїн", "крипта валюта"),
    ("¢", "cent", "coin currency", "цент", "гроші монета"),
    ("₹", "rupee", "inr india currency", "рупія", "індія валюта"),
    ("₩", "won", "krw korea currency", "вона", "корея валюта"),
    ("₺", "lira", "try turkey currency", "ліра", "туреччина валюта"),
    ("₪", "shekel", "ils currency", "шекель", "валюта"),
    ("₫", "dong", "vnd currency", "донг", "валюта"),
    ("₱", "peso", "php currency", "песо", "валюта"),
    ("₦", "naira", "ngn currency", "найра", "валюта"),
    ("฿", "baht", "thb currency", "бат", "валюта"),
    ("CHF", "swiss franc", "currency", "швейцарський франк", "валюта"),
    # Typographic & punctuation
    ("—", "em dash", "long dash typography", "довге тире", "типографіка пунктуація"),
    ("–", "en dash", "range dash typography", "середнє тире", "діапазон тире"),
    ("…", "ellipsis", "three dots typography", "трикрапка", "пунктуація крапки"),
    ("«", "left guillemet", "ukrainian quote open", "ліва лапка ялинка", "лапки відкрити"),
    ("»", "right guillemet", "ukrainian quote close", "права лапка ялинка", "лапки закрити"),
    ("„", "low double quote", "open quote", "нижня лапка", "лапки"),
    ("“", "left double quote", "smart quote open", "верхня ліва лапка", "лапки"),
    ("”", "right double quote", "smart quote close", "верхня права лапка", "лапки"),
    ("‘", "left single quote", "apostrophe", "ліва одинарна лапка", "лапки"),
    ("’", "right single quote", "apostrophe", "апостроф", "лапка"),
    ("•", "bullet", "list dot middle", "маркер списку", "крапка список"),
    ("·", "middle dot", "interpunct separator", "інтерпункт", "крапка роздільник"),
    ("◦", "white bullet", "hollow dot list", "порожній маркер", "коло список"),
    ("▪", "small black square", "bullet", "малий квадрат", "маркер"),
    ("▸", "small right triangle", "bullet arrow", "малий трикутник", "маркер"),
    ("§", "section sign", "legal paragraph", "параграф", "розділ закон"),
    ("¶", "pilcrow", "paragraph sign", "знак абзацу", "параграф"),
    ("†", "dagger", "footnote obelisk", "хрестик примітка", "типографіка"),
    ("‡", "double dagger", "footnote", "подвійний хрестик", "примітка"),
    ("№", "numero sign", "number ukrainian", "номер", "знак номера"),
    ("©", "copyright", "legal symbol", "копірайт", "авторське право"),
    ("®", "registered", "trademark legal", "зареєстровано", "торгова марка"),
    ("™", "trademark", "brand legal", "торгова марка", "знак бренд"),
    ("℗", "sound recording", "copyright audio", "фонограма", "авторське право"),
    ("℃", "celsius", "temperature degree", "градус цельсія", "температура"),
    ("℉", "fahrenheit", "temperature degree", "градус фаренгейта", "температура"),
    ("⌘", "command key", "mac keyboard", "клавіша command", "клавіатура"),
    ("⌥", "option key", "alt keyboard", "клавіша option", "клавіатура"),
    ("⇧", "shift key", "keyboard", "клавіша shift", "клавіатура"),
    ("⌃", "control key", "ctrl keyboard", "клавіша ctrl", "клавіатура"),
    ("⌫", "backspace key", "delete keyboard", "клавіша backspace", "видалити"),
    ("⌦", "delete key", "forward delete", "клавіша delete", "видалити"),
    ("⎋", "escape key", "esc keyboard", "клавіша esc", "вихід"),
    ("␣", "space symbol", "open box", "пробіл", "клавіша"),
    ("⏎", "return symbol", "enter key", "ввід enter", "клавіша"),
    # Decorative, geometric, checkmarks & music
    ("✓", "check mark", "done yes tick", "галочка", "готово так"),
    ("✔", "heavy check mark", "done yes tick bold", "жирна галочка", "готово так"),
    ("✗", "ballot x", "no wrong cancel", "хрестик", "ні скасувати"),
    ("✘", "heavy ballot x", "no error wrong", "жирний хрестик", "ні помилка"),
    ("☑", "checked box", "checkbox done", "позначений прапорець", "готово так"),
    ("☐", "empty box", "checkbox todo", "порожній прапорець", "список завдань"),
    ("☒", "crossed box", "checkbox no", "перекреслений квадрат", "ні"),
    ("★", "black star", "favorite rating", "зірка", "обране рейтинг"),
    ("☆", "white star", "outline favorite", "порожня зірка", "рейтинг"),
    ("✦", "four point star", "sparkle diamond", "чотирипроменева зірка", "іскра"),
    ("✧", "white sparkle", "outline star", "контурна іскра", "зірка"),
    ("✩", "outlined star", "sparkle", "зірочка контур", "зірка"),
    ("✪", "circled star", "badge", "зірка в колі", "значок"),
    ("✿", "flower", "cute decorative", "квіточка", "декор мило"),
    ("❀", "white flower", "cute decorative", "біла квітка", "декор"),
    ("❄", "snowflake", "winter cold", "сніжинка", "зима холод"),
    ("☀", "sun", "weather sunny light", "сонце", "світло погода"),
    ("☾", "crescent moon", "night dark", "місяць півмісяць", "ніч темно"),
    ("⚡", "lightning", "power fast bolt", "блискавка", "швидкість енергія"),
    ("♠", "spade suit", "cards", "піка", "карти масть"),
    ("♣", "club suit", "cards", "трефа", "карти масть"),
    ("♥", "heart suit", "cards love", "чирва серце", "карти любов"),
    ("♦", "diamond suit", "cards", "бубна", "карти масть"),
    ("♡", "outline heart", "love white heart", "контурне серце", "любов"),
    ("♪", "eighth note", "music melody", "нота", "музика мелодія"),
    ("♫", "beamed notes", "music song", "ноти", "музика пісня"),
    ("♬", "sixteenth notes", "music", "шістнадцяті ноти", "музика"),
    ("♭", "flat", "music pitch", "бемоль", "музика"),
    ("♯", "sharp", "music pitch", "дієз", "музика"),
    ("♮", "natural", "music pitch", "бекар", "музика"),
    ("●", "black circle", "dot filled", "чорне коло", "крапка"),
    ("○", "white circle", "ring hollow", "біле коло", "кільце"),
    ("◉", "fisheye", "radio selected", "коло з крапкою", "вибір"),
    ("■", "black square", "stop filled", "чорний квадрат", "фігура"),
    ("□", "white square", "outline box", "білий квадрат", "рамка"),
    ("▲", "up triangle", "delta filled", "трикутник вгору", "фігура"),
    ("△", "outline triangle", "shape", "контурний трикутник", "фігура"),
    ("▼", "down triangle", "dropdown", "трикутник вниз", "меню"),
    ("▽", "outline down triangle", "shape", "порожній трикутник вниз", "фігура"),
    ("◀", "left triangle", "back play", "трикутник вліво", "назад"),
    ("▶", "right triangle", "play start", "трикутник вправо", "відтворити"),
    ("◆", "black diamond", "rhombus", "чорний ромб", "фігура"),
    ("◇", "white diamond", "outline rhombus", "білий ромб", "фігура"),
    ("◈", "diamond dot", "decorative", "ромб з точкою", "декор"),
    ("─", "box horizontal", "line divider", "горизонтальна лінія", "роздільник"),
    ("│", "box vertical", "pipe line", "вертикальна лінія", "роздільник"),
    ("┌", "box top left", "corner", "кут верхній лівий", "рамка"),
    ("┐", "box top right", "corner", "кут верхній правий", "рамка"),
    ("└", "box bottom left", "corner", "кут нижній лівий", "рамка"),
    ("┘", "box bottom right", "corner", "кут нижній правий", "рамка"),
    ("├", "box tee left", "tree", "трійник лівий", "рамка дерево"),
    ("┤", "box tee right", "tree", "трійник правий", "рамка"),
    ("┬", "box tee top", "line", "трійник верхній", "рамка"),
    ("┴", "box tee bottom", "line", "трійник нижній", "рамка"),
    ("┼", "box cross", "grid", "перехрестя", "рамка сітка"),
    ("░", "light shade", "block progress", "легка штриховка", "блок"),
    ("▒", "medium shade", "block progress", "середня штриховка", "блок"),
    ("▓", "dark shade", "block progress", "темна штриховка", "блок"),
    ("█", "full block", "bar solid", "суцільний блок", "шкала"),
    ("⚖", "scales", "balance law justice", "терези", "баланс закон"),
    ("⚙", "gear", "settings cog", "шестірня", "налаштування"),
    ("⚠", "warning", "alert caution", "попередження", "увага трикутник"),
    ("♻", "recycle", "eco green", "переробка", "еко"),
    ("♀", "female symbol", "venus woman", "жіночий символ", "венера"),
    ("♂", "male symbol", "mars man", "чоловічий символ", "марс"),
    ("⚧", "transgender symbol", "gender", "трансгендер символ", "гендер"),
    ("☮", "peace symbol", "harmony", "мир символ", "пацифік"),
    ("☯", "yin yang", "balance harmony", "інь ян", "баланс гармонія"),
    ("✂", "scissors", "cut", "ножиці", "вирізати"),
    ("✉", "envelope", "mail email letter", "конверт", "пошта лист"),
    ("☎", "telephone", "phone call", "телефон", "дзвінок"),
    ("⌛", "hourglass", "wait time", "пісочний годинник", "час очікування"),
    ("⌚", "watch", "time clock", "годинник", "час"),
    ("⌘", "command", "shortcut mac", "команда", "клавіша"),
    ("⌥", "option", "alt shortcut", "опція", "клавіша"),
    ("…", "horizontal ellipsis", "more dots", "три крапки", "далі"),
    ("‽", "interrobang", "question exclamation", "інтеробанг", "питання оклик"),
    ("¿", "inverted question", "spanish question", "перевернутий знак питання", "іспанська"),
    ("¡", "inverted exclamation", "spanish exclamation", "перевернутий знак оклику", "іспанська"),
]


def main() -> int:
    repo = pathlib.Path(__file__).resolve().parent.parent
    out_path = repo / "assets" / "emoji" / "emoji.tsv"
    out_path.parent.mkdir(parents=True, exist_ok=True)

    print("Downloading Unicode 16.0 emoji-test.txt...", file=sys.stderr)
    emoji_test = fetch(EMOJI_TEST_URL)

    en_names: dict[str, str] = {}
    en_kw: dict[str, str] = {}
    uk_names: dict[str, str] = {}
    uk_kw: dict[str, str] = {}

    for key in ("en_base", "en_derived"):
        print(f"Downloading CLDR {key}...", file=sys.stderr)
        n, k = parse_cldr(fetch(CLDR_URLS[key]))
        en_names.update(n)
        en_kw.update(k)

    for key in ("uk_base", "uk_derived"):
        print(f"Downloading CLDR {key}...", file=sys.stderr)
        n, k = parse_cldr(fetch(CLDR_URLS[key]))
        uk_names.update(n)
        uk_kw.update(k)

    entries: list[tuple[int, str, str, str, str, str]] = []
    seen_texts: set[str] = set()
    group = ""
    subgroup = ""
    line_re = re.compile(r"^[0-9A-F ]+;\s*fully-qualified\s*#\s*(\S+)\s+E[0-9.]+\s+(.+)$")

    for raw_line in emoji_test.splitlines():
        line = raw_line.strip()
        if line.startswith("# group:"):
            group = line.split(":", 1)[1].strip()
            continue
        if line.startswith("# subgroup:"):
            subgroup = line.split(":", 1)[1].strip()
            continue
        m = line_re.match(line)
        if not m:
            continue
        emoji = m.group(1)
        if has_skin_tone(emoji):
            continue
        fallback_name = clean_field(m.group(2))
        cat = map_category(group, subgroup)
        if emoji in seen_texts:
            continue
        seen_texts.add(emoji)

        en_n, en_k = lookup_cldr(emoji, en_names, en_kw)
        uk_n, uk_k = lookup_cldr(emoji, uk_names, uk_kw)
        if not en_n:
            en_n = fallback_name
        if not uk_n:
            uk_n = en_n
        entries.append((cat, emoji, en_n, en_k, uk_n, uk_k))

    for text, en_n, en_k, uk_n, uk_k in KAOMOJI_ENTRIES:
        if text in seen_texts:
            continue
        seen_texts.add(text)
        entries.append((9, clean_field(text), clean_field(en_n), clean_field(en_k), clean_field(uk_n), clean_field(uk_k)))

    for text, en_n, en_k, uk_n, uk_k in SYMBOL_ENTRIES:
        if text in seen_texts:
            continue
        seen_texts.add(text)
        entries.append((10, clean_field(text), clean_field(en_n), clean_field(en_k), clean_field(uk_n), clean_field(uk_k)))

    with out_path.open("w", encoding="utf-8", newline="\n") as fh:
        for cat, text, en_n, en_k, uk_n, uk_k in entries:
            fh.write(f"{cat}\t{text}\t{en_n}\t{en_k}\t{uk_n}\t{uk_k}\n")

    counts: dict[int, int] = {}
    for cat, *_ in entries:
        counts[cat] = counts.get(cat, 0) + 1
    print(f"Wrote {len(entries)} entries to {out_path} ({out_path.stat().st_size:,} bytes)", file=sys.stderr)
    for cat in sorted(counts):
        print(f"  category {cat:2d}: {counts[cat]}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
