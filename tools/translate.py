#!/usr/bin/env python3
"""Fills the empty texts of resources/translations/app_<lang>.ts with the help of a language model.

  translate.py status                    how much is missing
  translate.py next  fr [--size 40]      prints texts to translate, with all a model has to know
  translate.py apply fr                  takes the answers from .translate/fr.json, then prints the next texts
  translate.py auto  fr --url U --model M   does both by itself, with any OpenAI-compatible server (key: TRANSLATE_API_KEY)
  translate.py finish                    checks all languages and makes the .qm files that go into the app

Only empty texts are filled. What a person has translated is never changed. New texts stay marked as
"unfinished", so that Qt Linguist shows what nobody has looked at yet; the app uses them all the same.
Update the .ts files from the source first: translate.sh or translate.ps1. Needs only Python 3.8.
"""
import argparse
import collections
import hashlib
import html
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FOLDER = ROOT / "resources" / "translations"
WORK = ROOT / ".translate"
WORDS = Path(__file__).resolve().parent / "translate-words.json"
OLD = "v2.0.0-alpha1"  # texts of the old UI: good examples of the wording

NAMES = {"zh": "Simplified Chinese", "fr": "French", "de": "German", "es": "Spanish (Spain)",
         "pt": "Brazilian Portuguese", "en": "English"}
STYLE = {
    "zh": "Address the user as 你, not 您. Use full-width punctuation (，。：？（）“”), but keep three ASCII dots where the "
          "English has them. No spaces between Chinese and Latin letters or numbers. Short, natural wording as in good Chinese "
          "apps, not word for word.",
    "fr": "Address the user with vous. Buttons and menus are infinitives (Ouvrir, not Ouvrez), titles and labels are nouns. "
          "Only the first word gets a capital. « » for quotes. Mind gender and number: the code shows what \"None\" or \"All\" stands for.",
    "de": "Address the user as Sie. Buttons and menus are infinitives (Notizbuch öffnen). „ “ for quotes. Mind gender and case.",
    "es": "Address the user as usted, best without naming them. Buttons and menus are infinitives (Abrir). Only the first word "
          "gets a capital. ¿ ? and ¡ ! in pairs.",
    "pt": "Address the user as você. Buttons and menus are infinitives (Abrir). Only the first word gets a capital.",
    "en": "The text is English already: only write out the forms, such as \"%n page\" and \"%n pages\" for \"%n page(s)\".",
}
FORMS = {
    "fr": "two forms: first for 0 and 1, then for more", "pt": "two forms: first for 0 and 1, then for more",
    "de": "two forms: first for 1, then for all others", "es": "two forms: first for 1, then for all others",
    "en": "two forms: first for 1, then for all others", "zh": "one form",
}
RULES = """You translate the user interface of SpeedyNote, an app for handwritten notes and PDFs, from English to {name}.

- {style}
- Say what the English means, in the words a good app would use in {name}. The English is plain on purpose: be as plain, short and friendly.
- "so far" shows how similar texts were translated. The list of words counts more, and an old translation can be wrong.
- Look at the code line below a text: it shows whether it is a button, a title, a state or a message, and what a word means there.
- Buttons, menus and labels have little room: not much longer than the English.
- Keep exactly: %1 %2 %n, line breaks (\\n), names of keys (Ctrl+S), options (--force), <words in angle brackets>, file endings, SpeedyNote, PDF, LaTeX, Markdown.
- A & before a letter marks the key for a menu: keep one &, before a letter of your word{amp}.
- No long dashes (—) unless the English has one. Add no explanations and leave nothing out.
- [forms] behind a text: it depends on a number. Answer with a list, {forms}. Every form contains %n.
- If a text stands in several places that need different words, answer with one for each: {{"Shelf": "…", "TextBar": "…"}}."""
ANSWER = """Answer with one JSON object, from the sign in front of each text to its translation, such as
{"a1b2c3d4": "…", "e5f6a7b8": ["…", "…"]}"""


# ----- The .ts files. They are changed as text, so that nothing else in them moves. -----

MESSAGE = re.compile(r"<message[^>]*>.*?</message>", re.S)
CONTEXT = re.compile(r"<context>.*?</context>", re.S)
TRANSLATION = re.compile(r"<translation(?P<type>[^>]*?)(?:/>|>(?P<body>.*?)</translation>)", re.S)
FORM = re.compile(r"<numerusform[^>]*?(?:/>|>(.*?)</numerusform>)", re.S)


def escaped(text):
    """As Qt writes it."""
    text = html.escape(text, quote=False).replace('"', "&quot;").replace("'", "&apos;")
    return "".join(f"&#x{ord(c):x};" if ord(c) > 0x7F and c.isspace() else c for c in text)


class Message:
    def __init__(self, context, block, start):
        self.context, self.block, self.start = context, block, start
        self.source = html.unescape(re.search(r"<source>(.*?)</source>", block, re.S).group(1))
        self.plural = 'numerus="yes"' in block.split(">", 1)[0]
        self.places = re.findall(r'<location filename="([^"]+)" line="(\d+)"', block)
        comment = re.search(r"<(?:extracomment|comment)>(.*?)</", block, re.S)
        self.comment = html.unescape(comment.group(1)) if comment else ""
        found = TRANSLATION.search(block)
        body = found.group("body") or ""
        self.texts = [html.unescape(t) for t in FORM.findall(body)] if self.plural else [html.unescape(body)]
        self.gone = "obsolete" in found.group("type") or "vanished" in found.group("type")

    key = property(lambda self: self.context + "\0" + self.source)
    empty = property(lambda self: not self.texts or not all(t.strip() for t in self.texts))

    def filled(self, texts):
        if self.plural:
            inside = "".join(f"\n            <numerusform>{escaped(t)}</numerusform>" for t in texts) + "\n        "
        else:
            inside = escaped(texts[0])
        new = f'<translation type="unfinished">{inside}</translation>'
        return TRANSLATION.sub(lambda _: new, self.block, count=1)


def parse(text):
    messages = []
    for context in CONTEXT.finditer(text):
        name = html.unescape(re.search(r"<name>(.*?)</name>", context.group(), re.S).group(1))
        for found in MESSAGE.finditer(context.group()):
            messages.append(Message(name, found.group(), context.start() + found.start()))
    return [m for m in messages if not m.gone]


def sign_of(source):
    return hashlib.sha1(source.encode()).hexdigest()[:8]


class Language:
    def __init__(self, code):
        self.code = code
        self.path = FOLDER / f"app_{code}.ts"
        if not self.path.exists():
            sys.exit(f"There is no {self.path}. See docs/TRANSLATION_GUIDE.md for how to begin a language.")
        self.made_path = WORK / f"{code}.made.json"
        self.made = set(json.loads(self.made_path.read_text("utf-8"))) if self.made_path.exists() else set()
        self.read()

    def read(self):
        with open(self.path, encoding="utf-8", newline="") as file:
            self.text = file.read()
        self.messages = parse(self.text)
        self.groups = collections.OrderedDict()  # one text is asked for once, wherever it stands
        for message in self.messages:
            # English is only there for its forms
            if self.code != "en" or message.plural:
                self.groups.setdefault(sign_of(message.source), []).append(message)
        for sign, group in self.groups.items():
            assert len({m.source for m in group}) == 1, f"two texts with the sign {sign}"

    def missing(self):
        return [sign for sign, group in self.groups.items() if any(m.empty for m in group)]

    def forms(self):
        return max((len(m.texts) for m in self.messages if m.plural), default=1) or 1

    def take(self, answers):
        """Writes the good answers into the file. Returns what is wrong with the others."""
        wrong, changes, long = [], [], {}
        for sign, answer in answers.items():
            group = self.groups.get(sign)
            if not group:
                wrong.append(f"{sign}: there is no such text")
                continue
            mine = [m for m in group if m.empty or m.key in self.made]
            if not mine:
                wrong.append(f"{sign}: was translated by a person and stays")
                continue
            for message in mine:
                texts = answer
                if isinstance(answer, dict):
                    texts = answer.get(message.context)
                    if texts is None:
                        wrong.append(f"{sign}: nothing for {message.context}")
                        continue
                texts = [texts] if isinstance(texts, str) else texts
                if not isinstance(texts, list) or not all(isinstance(t, str) for t in texts):
                    wrong.append(f"{sign}: neither a text nor a list of texts")
                    break
                texts = [self.tidy(message.source, t) for t in texts]
                fault = self.fault(message, texts)
                if fault:
                    wrong.append(f"{sign}: {fault}")
                    break
                if len(message.source) < 25 and max(map(len, texts)) > 2 * len(message.source) + 8:
                    long[sign] = (f"{sign}: {json.dumps(message.source, ensure_ascii=False)} became rather long "
                                  f"({json.dumps(texts[-1], ensure_ascii=False)}). Send a shorter one if there is one.")
                changes.append((message, texts))
        if changes:
            text = self.text
            for message, texts in sorted(changes, key=lambda c: -c[0].start):
                end = message.start + len(message.block)
                text = text[:message.start] + message.filled(texts) + text[end:]
                self.made.add(message.key)
            write(self.path, text)
            WORK.mkdir(exist_ok=True)
            write(self.made_path, json.dumps(sorted(self.made), ensure_ascii=False, indent=0))
            self.read()
        return len(changes), wrong, list(long.values())

    def tidy(self, source, text):
        """What can be put right without asking."""
        start = source[:len(source) - len(source.lstrip())]
        end = source[len(source.rstrip()):]
        text = start + text.strip() + end
        if self.code == "fr":  # a sign is never alone at the start of a line
            text = re.sub(r"(?<=\S) (?=[:;!?»])", "\u00a0", text)
            text = re.sub(r"(?<=«) (?=\S)", "\u00a0", text)
        return text

    def fault(self, message, texts):
        forms = self.forms() if message.plural else 1
        if len(texts) != forms:
            return f"{forms} form(s) needed, {len(texts)} given"
        for text in texts:
            if not text.strip():
                return "empty"
            for what, pattern in KEPT:
                want, got = (sorted(re.findall(pattern, t)) for t in (message.source, text))
                if want != got:
                    return f"{what} must stay the same: {show(want)}, not {show(got)}"
            for option in re.findall(r"(?<![\w-])--?[a-z][\w-]*", message.source):
                if option not in text:
                    return f"{option} must stay the same"
            if "—" in text and "—" not in message.source:
                return "has a long dash (—) that the English has not"
            if self.code != "en" and text == message.source and len(re.findall(r"[a-z]{2,}", re.sub(r"<.*?>|--\S+", "", text))) > 3:
                return "is still English"
        return None


KEPT = [
    ("%1, %2 and %n", r"%L?\d+|%n"),
    ("line breaks", r"\n"),
    ("words in <>", r"<[^<>\n]+>"),
    ("the & of the menu", r"&(?=\w)"),
    ("file endings", r"\*\.\w+"),
    ("keys", r"\b(?:Ctrl|Shift|Alt|Cmd)\+\w+"),
    ("web addresses", r"https?://[\w./-]*"),
    ("**", r"\*\*"),
    ("SpeedyNote", r"SpeedyNote"),
]


def show(found):
    return " ".join(json.dumps(f)[1:-1] for f in found) or "none"


def write(path, text):
    new = path.with_name(path.name + ".new")
    with open(new, "w", encoding="utf-8", newline="") as file:
        file.write(text)
    os.replace(new, path)


# ----- What the model gets to see -----

class Known:
    """The fixed words, and what is translated already."""

    def __init__(self, language):
        self.code = language.code
        self.words = {w: t for w, t in json.loads(WORDS.read_text("utf-8")).items() if isinstance(t, dict)}
        self.pairs = {}
        old = subprocess.run(["git", "show", f"{OLD}:resources/translations/app_{self.code}.ts"], cwd=ROOT,
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) if shutil.which("git") else None
        if old and old.returncode == 0:
            self.learn(parse(old.stdout.decode("utf-8").replace("\r\n", "\n")))
        self.learn(language.messages)

    def learn(self, messages):
        for message in messages:
            if not message.plural and not message.empty and len(message.source) < 90:
                self.pairs[message.source] = message.texts[0]
        self.stems = {source: stems(source) for source in self.pairs}
        self.count = collections.Counter(s for found in self.stems.values() for s in found)

    def similar(self, source, most=2):
        mine = stems(source)
        rated = []
        for other, theirs in self.stems.items():
            both = mine & theirs
            if len(both) * 3 >= max(len(mine), len(theirs)):  # a third of the words, or it is no help
                alike = sum(1 / self.count[s] for s in both) * len(both) / (len(mine | theirs) or 1)
                rated.append((other != source, -alike, other))
        return [(other, self.pairs[other]) for _, _, other in sorted(rated)[:most]]

    def words_in(self, texts):
        whole = " ".join(texts).lower()
        lines = []
        for word, entry in self.words.items():
            if self.code in entry and re.search(rf"\b{re.escape(word)}", whole):
                about = f" ({entry['about']})" if "about" in entry else ""
                lines.append(f"  {word}{about} = {entry[self.code]}")
        return lines


def stems(text):
    return {w[:6] for w in re.findall(r"[a-z]{3,}", text.lower())} - {"the", "and", "for", "with", "this", "that", "not", "are", "can"}


def code_at(message, wide):
    for name, line in message.places[:1]:
        path = (FOLDER / name).resolve()
        if ROOT not in path.parents or not path.exists():
            return ""
        lines = path.read_text("utf-8", "replace").splitlines()
        at = int(line) - 1
        near = [text.strip()[:170] for text in lines[max(0, at - wide):at + wide + 1]]
        # (the file may have changed since the texts were collected)
        first = re.search(r"\w+", message.source)
        if first and any(first.group() in text for text in near):
            return " ⏎ ".join(text for text in near if text)
    return ""


def questions(language, known, signs):
    lines = []
    texts = [language.groups[sign][0].source for sign in signs]
    words = known.words_in(texts)
    if words:
        lines += ["Always translate these words like this:", *words, ""]
    lines.append("The texts:")
    for sign, source in zip(signs, texts):
        group = [m for m in language.groups[sign] if m.empty]
        lines.append(f"{sign} {json.dumps(source, ensure_ascii=False)}" + (" [forms]" if group[0].plural else ""))
        for message in group[:4]:
            code = code_at(message, 1 if len(source) < 30 else 0)
            lines.append(f"   in {message.context}" + (f": {code}" if code else ""))
            if message.comment:
                lines.append(f"   note: {message.comment}")
        if language.code != "en":
            for other, text in known.similar(source):
                lines.append(f"   so far: {json.dumps(other, ensure_ascii=False)} = {json.dumps(text, ensure_ascii=False)}")
    return "\n".join(lines)


def rules(code):
    return RULES.format(name=NAMES.get(code, code), style=STYLE.get(code, "Use the usual style of apps in this language."),
                        forms=FORMS.get(code, "with as many forms as Qt has for this language"),
                        amp=", in Chinese as (&F) behind it" if code == "zh" else "")


def batch(language, size, skip=()):
    """Texts of one part of the app together, and not too many letters."""
    signs, letters = [], 0
    for sign in language.missing():
        if sign in skip:
            continue
        letters += len(language.groups[sign][0].source)
        if signs and (len(signs) >= size or letters > 4000):
            break
        signs.append(sign)
    return signs


def print_next(language, size, with_rules):
    signs = batch(language, size)
    if not signs:
        print(f"Nothing is missing in {language.code} any more. When all languages are done: python3 tools/translate.py finish")
        return
    if with_rules:
        print(rules(language.code) + "\n")
    print(questions(language, Known(language), signs))
    print(f"\n{ANSWER}\nWrite it to .translate/{language.code}.json (a new file, UTF-8), then run: "
          f"python3 tools/translate.py apply {language.code}\nTranslate them yourself, not with another script. "
          f"{len(language.missing())} texts are left, these {len(signs)} included.")


def read_answer(text):
    start, end = text.find("{"), text.rfind("}")
    if start < 0 or end < start:
        raise ValueError("there is no JSON object in it")
    answer = json.loads(text[start:end + 1], strict=False)
    if not isinstance(answer, dict):
        raise ValueError("it is not a JSON object")
    return answer


# ----- The commands -----

def codes():
    return sorted(p.stem[4:] for p in FOLDER.glob("app_*.ts"))


def status(_):
    for code in codes():
        language = Language(code)
        print(f"{code}  {len(language.missing()):5} of {len(language.groups)} texts are missing")


def next_texts(args):
    print_next(Language(args.lang), args.size, True)


def apply(args):
    language = Language(args.lang)
    path = WORK / f"{args.lang}.json"
    if not path.exists():
        sys.exit(f"There is no {path}. Write the answers there first.")
    try:
        answers = read_answer(path.read_text("utf-8"))
    except ValueError as error:
        sys.exit(f"{path} can't be read: {error}. Nothing was changed. Correct the file and run this again.")
    count, wrong, hints = language.take(answers)
    os.replace(path, WORK / f"{args.lang}.last.json")
    print(f"{count} entries written, {len(wrong)} answers not taken.")
    print("\n".join(["  " + w for w in wrong] + ["  (" + h + ")" for h in hints]))
    print_next(language, args.size, False)


def ask(url, model, key, talk):
    request = urllib.request.Request(url.rstrip("/") + "/chat/completions", json.dumps({"model": model, "messages": talk}).encode(),
                                     {"Content-Type": "application/json", "User-Agent": "translate.py",
                                      **({"Authorization": f"Bearer {key}"} if key else {})})
    for wait in (5, 20, 60, None):
        try:
            with urllib.request.urlopen(request, timeout=300) as reply:
                return json.load(reply)["choices"][0]["message"]["content"] or ""
        except urllib.error.HTTPError as error:
            if wait is None or error.code not in (408, 409, 429, 500, 502, 503, 504, 529):
                sys.exit(f"The server says {error.code}: {error.read().decode('utf-8', 'replace')[:500]}")
        except OSError as error:
            if wait is None:
                sys.exit(f"The server can't be reached: {error}")
        print(f"  waiting {wait} s for the server", flush=True)
        time.sleep(wait)


def auto(args):
    key = os.environ.get("TRANSLATE_API_KEY", "")
    language = Language(args.lang)
    known, tries, done = Known(language), collections.Counter(), 0
    while not args.limit or done < args.limit:
        # What failed three times is left for a person
        signs = batch(language, min(args.size, args.limit - done) if args.limit else args.size,
                      {s for s, n in tries.items() if n >= 3})
        if not signs:
            break
        tries.update(signs)
        talk = [{"role": "system", "content": rules(args.lang) + "\n\n" + ANSWER + "\nWrite nothing else."},
                {"role": "user", "content": questions(language, known, signs)}]
        said = ask(args.url, args.model, key, talk)
        for again in (True, False):
            try:
                answers = {s: a for s, a in read_answer(said).items() if s in signs}
                count, wrong, hints = language.take(answers)
            except ValueError as error:
                count, wrong, hints = 0, [f"the answer can't be read: {error}"], []
            left = [s for s in signs if s in language.missing()]
            for line in wrong:
                print("  " + line)
            if not left or not again:
                break
            talk += [{"role": "assistant", "content": said},
                     {"role": "user", "content": "These were not taken:\n" + "\n".join(wrong)
                      + f"\nStill needed: {' '.join(left)}\nAnswer with one JSON object for these only."}]
            said = ask(args.url, args.model, key, talk)
        done += len(signs)
        print(f"{args.lang}: {len(language.missing())} left", flush=True)
    for sign in language.missing() if not args.limit else []:
        print(f"  not done: {json.dumps(language.groups[sign][0].source, ensure_ascii=False)}")


def lrelease():
    for name in ("lrelease", "lrelease-qt6", "/usr/lib/qt6/bin/lrelease", "/opt/homebrew/bin/lrelease",
                 r"C:\msys64\clang64\bin\lrelease-qt6.exe", r"C:\msys64\clang64\bin\lrelease.exe"):
        if shutil.which(name):
            return shutil.which(name)
    sys.exit("lrelease isn't found, it belongs to the Qt Linguist tools. The .qm files were not made.")


def finish(_):
    for code in codes():
        language = Language(code)
        print(f"{code}: {len(language.missing())} missing")
        for message in language.messages:
            fault = None if message.empty else language.fault(message, message.texts)
            if fault:
                print(f"  look at {message.context}, {json.dumps(message.source[:60], ensure_ascii=False)}: {fault}")
    tool = lrelease()
    for code in codes():
        path = FOLDER / f"app_{code}.ts"
        done = subprocess.run([tool, str(path), "-qm", str(path.with_suffix(".qm"))], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, universal_newlines=True)
        print(done.stdout.strip())
        if done.returncode:
            sys.exit(f"lrelease failed for {code}")


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parts = parser.add_subparsers(dest="command", required=True)
    parts.add_parser("status").set_defaults(run=status)
    for name, run in (("next", next_texts), ("apply", apply), ("auto", auto)):
        part = parts.add_parser(name)
        part.add_argument("lang", choices=codes())
        part.add_argument("--size", type=int, default=40, help="texts at once")
        part.set_defaults(run=run)
    part.add_argument("--url", required=True, help="such as http://localhost:11434/v1")
    part.add_argument("--model", required=True)
    part.add_argument("--limit", type=int, default=0, help="only about so many texts, to try it")
    parts.add_parser("finish").set_defaults(run=finish)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
