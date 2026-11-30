"""
Tiny dependency-free transliterator: Devanagari (Hindi) & Gurmukhi (Punjabi)
-> readable Latin text, used only for the ESP32's ASCII-only OLED screen.

    "नमस्ते! मैं आपकी क्या सहायता कर सकता हूँ?"
 -> "namaste! main aapki kya sahayata kar sakta hun?"
"""

import unicodedata

# Independent vowels
_VOWELS = {
    # Devanagari
    "अ": "a", "आ": "aa", "इ": "i", "ई": "ee", "उ": "u", "ऊ": "oo", "ऋ": "ri",
    "ए": "e", "ऐ": "ai", "ओ": "o", "औ": "au", "ऑ": "o", "ॲ": "e",
    # Gurmukhi
    "ਅ": "a", "ਆ": "aa", "ਇ": "i", "ਈ": "ee", "ਉ": "u", "ਊ": "oo",
    "ਏ": "e", "ਐ": "ai", "ਓ": "o", "ਔ": "au",
}

# Consonants (inherent vowel "a" added separately)
_CONSONANTS = {
    # Devanagari
    "क": "k", "ख": "kh", "ग": "g", "घ": "gh", "ङ": "n",
    "च": "ch", "छ": "chh", "ज": "j", "झ": "jh", "ञ": "n",
    "ट": "t", "ठ": "th", "ड": "d", "ढ": "dh", "ण": "n",
    "त": "t", "थ": "th", "द": "d", "ध": "dh", "न": "n",
    "प": "p", "फ": "ph", "ब": "b", "भ": "bh", "म": "m",
    "य": "y", "र": "r", "ल": "l", "व": "v", "श": "sh", "ष": "sh",
    "स": "s", "ह": "h", "ळ": "l",
    "क़": "q", "ख़": "kh", "ग़": "gh", "ज़": "z", "ड़": "r", "ढ़": "rh",
    "फ़": "f", "य़": "y",
    # Gurmukhi
    "ਕ": "k", "ਖ": "kh", "ਗ": "g", "ਘ": "gh", "ਙ": "n",
    "ਚ": "ch", "ਛ": "chh", "ਜ": "j", "ਝ": "jh", "ਞ": "n",
    "ਟ": "t", "ਠ": "th", "ਡ": "d", "ਢ": "dh", "ਣ": "n",
    "ਤ": "t", "ਥ": "th", "ਦ": "d", "ਧ": "dh", "ਨ": "n",
    "ਪ": "p", "ਫ": "ph", "ਬ": "b", "ਭ": "bh", "ਮ": "m",
    "ਯ": "y", "ਰ": "r", "ਲ": "l", "ਵ": "v", "ੜ": "r",
    "ਸ": "s", "ਹ": "h", "ਸ਼": "sh", "ਖ਼": "kh", "ਗ਼": "gh",
    "ਜ਼": "z", "ਫ਼": "f", "ਲ਼": "l",
}

# Dependent vowel signs (matras)
_MATRAS = {
    # Devanagari
    "ा": "aa", "ि": "i", "ी": "ee", "ु": "u", "ू": "oo", "ृ": "ri",
    "े": "e", "ै": "ai", "ो": "o", "ौ": "au", "ॉ": "o", "ॅ": "e",
    # Gurmukhi
    "ਾ": "aa", "ਿ": "i", "ੀ": "ee", "ੁ": "u", "ੂ": "oo",
    "ੇ": "e", "ੈ": "ai", "ੋ": "o", "ੌ": "au",
}

_VIRAMA = {"्", "੍"}
_NASAL = {"ं": "n", "ँ": "n", "ੰ": "n", "ਂ": "n"}
_VISARGA = {"ः": "h"}
_NUKTA = {"़", "਼"}
_ADDAK = "ੱ"  # Gurmukhi gemination: doubles the next consonant
_PUNCT = {"।": ".", "॥": ".", "॰": "."}
_DIGITS = {chr(0x0966 + i): str(i) for i in range(10)}
_DIGITS.update({chr(0x0A66 + i): str(i) for i in range(10)})


def _is_letter_char(ch: str) -> bool:
    return ch in _CONSONANTS or ch in _VOWELS or ch in _MATRAS or ch in _NASAL


def to_ascii_display(text: str) -> str:
    """Transliterate Hindi/Punjabi to Latin; leave other ASCII text as-is."""
    if not text:
        return ""
    # Compose nukta forms (e.g. क + ़ -> क़) where Unicode allows
    text = unicodedata.normalize("NFC", text)

    out = []
    i = 0
    n = len(text)
    pending_double = False

    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""

        # nukta following a consonant: combine
        if nxt in _NUKTA and (ch + "़") in _CONSONANTS:
            ch = ch + "़"
            i += 1
            nxt = text[i + 1] if i + 1 < n else ""
        elif nxt in _NUKTA and (ch + "਼") in _CONSONANTS:
            ch = ch + "਼"
            i += 1
            nxt = text[i + 1] if i + 1 < n else ""

        if ch in _CONSONANTS:
            base = _CONSONANTS[ch]
            if pending_double:
                out.append(base[0])
                pending_double = False
            out.append(base)
            # Decide the vowel after the consonant
            if nxt in _MATRAS:
                out.append(_MATRAS[nxt])
                i += 2
                continue
            if nxt in _VIRAMA:
                i += 2
                continue
            # Inherent "a": drop it at the end of a word (Hindi schwa deletion)
            after = text[i + 1] if i + 1 < n else ""
            if after in _NASAL or after == _ADDAK or _is_letter_char(after):
                out.append("a")
            i += 1
            continue

        if ch == _ADDAK:
            pending_double = True
        elif ch in _VOWELS:
            out.append(_VOWELS[ch])
        elif ch in _MATRAS:
            out.append(_MATRAS[ch])
        elif ch in _NASAL:
            out.append(_NASAL[ch])
        elif ch in _VISARGA:
            out.append(_VISARGA[ch])
        elif ch in _PUNCT:
            out.append(_PUNCT[ch])
        elif ch in _DIGITS:
            out.append(_DIGITS[ch])
        elif ch in _VIRAMA or ch in _NUKTA or ch in ("‌", "‍"):
            pass
        elif ord(ch) < 128:
            out.append(ch)
        else:
            # Other non-ASCII (curly quotes, dashes, emoji): best-effort ASCII
            repl = {"‘": "'", "’": "'", "“": '"', "”": '"', "–": "-", "—": "-", "…": "..."}
            out.append(repl.get(ch, ""))
        i += 1

    result = "".join(out)
    # collapse extra spaces
    return " ".join(result.split())
