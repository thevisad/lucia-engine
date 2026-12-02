#!/usr/bin/env python3
"""Makes the files a Kokoro voice part needs to speak Japanese or Mandarin (docs/scripting/speech.mdx).

  voice_languages.py japanese --unidic <dicdir> --words <ja_words.txt> --out <folder>
      The dictionary of a UniDic in MeCab's binary form (unidic-lite 1.0.8: UniDic 2.1.2, BSD-3-Clause), with each
      word's features cut to the pronunciation misaki's Japanese reads, and misaki's list of Japanese words
      (misaki/data/ja_words.txt, Apache-2.0). Needs only Python.

  voice_languages.py chinese --out <folder>
      jieba's dictionary and word model (MIT), pypinyin's readings (MIT) in misaki's form, and how misaki says each
      syllable. Run it with the misaki release the voice was trained with installed (pip install "misaki[zh]").

Each command prints the "lexicon" entries of the files it wrote, with their sizes and sha256, for the voice part's
"languages" object.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import sys

MECAB_MAGIC = 0xEF718F77
MECAB_VERSION = 102
HEADER = struct.Struct('<10I32s')
TOKEN = struct.Struct('<HHHhII')


def csv_fields(feature):
    """MeCab's CSV: a field with a comma in it is quoted."""
    fields, field, quoted, at = [], '', False, 0
    while at < len(feature):
        c = feature[at]
        if quoted:
            if c == '"' and at + 1 < len(feature) and feature[at + 1] == '"':
                field += '"'
                at += 1
            elif c == '"':
                quoted = False
            else:
                field += c
        elif c == '"':
            quoted = True
        elif c == ',':
            fields.append(field)
            field = ''
        else:
            field += c
        at += 1
    fields.append(field)
    return fields


def pronunciation(feature):
    """What misaki's cutlet reads for a known word: pron, else kana, else the word as written (an empty string).

    UniDic 2.1.2 (26 fields) leaves both empty for a symbol, where UniDic 3.1 (29 fields), which misaki was made with,
    has "*": "*" says nothing, as it does there.
    """
    fields = csv_fields(feature)
    if len(fields) >= 29:
        pron, kana = fields[9], fields[20]
    elif len(fields) >= 26:
        pron, kana = fields[9], fields[17]
        if not pron and not kana:
            return '*'
    else:
        return ''
    return pron or kana


def slim_dictionary(source, target):
    with open(source, 'rb') as f:
        data = f.read()
    magic, version, kind, lexicon, left, right, dsize, tsize, fsize, dummy, charset = HEADER.unpack_from(data, 0)
    if magic ^ MECAB_MAGIC != len(data) or version != MECAB_VERSION or kind != 0:
        sys.exit(f'{source} is not a MeCab system dictionary')
    darts = data[HEADER.size:HEADER.size + dsize]
    tokens = data[HEADER.size + dsize:HEADER.size + dsize + tsize]
    features = data[HEADER.size + dsize + tsize:]
    blob, offsets, out = bytearray(), {}, bytearray()
    for at in range(0, len(tokens), TOKEN.size):
        lc, rc, pos, cost, feature, compound = TOKEN.unpack_from(tokens, at)
        end = features.index(b'\0', feature)
        said = pronunciation(features[feature:end].decode('utf-8'))
        if said not in offsets:
            offsets[said] = len(blob)
            blob += said.encode('utf-8') + b'\0'
        out += TOKEN.pack(lc, rc, pos, cost, offsets[said], compound)
    size = HEADER.size + len(darts) + len(out) + len(blob)
    header = HEADER.pack(MECAB_MAGIC ^ size, version, kind, lexicon, left, right, dsize, tsize, len(blob), dummy, charset)
    with open(target, 'wb') as f:
        f.write(header + darts + bytes(out) + bytes(blob))


def japanese(arguments):
    os.makedirs(arguments.out, exist_ok=True)
    slim_dictionary(os.path.join(arguments.unidic, 'sys.dic'), os.path.join(arguments.out, 'sys.dic'))
    for name in ('unk.dic', 'char.bin', 'matrix.bin'):
        shutil.copyfile(os.path.join(arguments.unidic, name), os.path.join(arguments.out, name))
    shutil.copyfile(arguments.words, os.path.join(arguments.out, 'words.txt'))
    licence = 'BSD-3-Clause (UniDic 2.1.2, by unidic-lite; pronunciations only)'
    return [('sys.dic', licence), ('unk.dic', licence), ('char.bin', licence), ('matrix.bin', licence),
            ('words.txt', 'Apache-2.0 (misaki)')]


def chinese(arguments):
    import jieba
    from jieba.finalseg import prob_emit, prob_start, prob_trans
    from misaki.zh import ZHG2P
    from pypinyin import Style
    from pypinyin.constants import PHRASES_DICT, PINYIN_DICT
    from pypinyin.converter import UltimateConverter

    os.makedirs(arguments.out, exist_ok=True)
    shutil.copyfile(os.path.join(os.path.dirname(jieba.__file__), 'dict.txt'), os.path.join(arguments.out, 'words.txt'))
    with open(os.path.join(arguments.out, 'hmm.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for state, value in prob_start.P.items():
            f.write(f'start\t{state}\t{value!r}\n')
        for state, row in prob_trans.P.items():
            for to, value in row.items():
                f.write(f'trans\t{state}{to}\t{value!r}\n')
        for state, row in prob_emit.P.items():
            for character, value in sorted(row.items()):
                f.write(f'emit\t{state}{character}\t{value!r}\n')

    # The readings as lazy_pinyin(word, Style.TONE3, neutral_tone_with_five=True) gives them, the call misaki makes.
    converter = UltimateConverter(neutral_tone_with_five=True)
    syllables = set()

    def tone3(han, reading):
        said = converter.convert_style(han, reading, Style.TONE3, True)
        syllables.add(said)
        return said

    with open(os.path.join(arguments.out, 'phrases.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for phrase, readings in sorted(PHRASES_DICT.items()):
            f.write(phrase + '\t' + ' '.join(tone3(han, reading[0]) for han, reading in zip(phrase, readings)) + '\n')
    with open(os.path.join(arguments.out, 'characters.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for point, readings in sorted(PINYIN_DICT.items()):
            han = chr(point)
            f.write(han + '\t' + tone3(han, readings.split(',')[0]) + '\n')
    with open(os.path.join(arguments.out, 'syllables.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for syllable in sorted(syllables):
            try:
                said = ZHG2P.py2ipa(syllable)
            except (ValueError, AssertionError):
                continue
            f.write(f'{syllable}\t{said}\n')
    return [('words.txt', 'MIT (jieba)'), ('hmm.txt', 'MIT (jieba)'), ('phrases.txt', 'MIT (pypinyin)'),
            ('characters.txt', 'MIT (pypinyin)'), ('syllables.txt', 'MIT (pinyin-to-ipa, as misaki uses it)')]


def entry(folder, name, licence, prefix):
    path = os.path.join(folder, name)
    digest = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            digest.update(block)
    return {'path': prefix + name, 'bytes': os.path.getsize(path), 'sha256': digest.hexdigest(), 'url': None, 'licence': licence}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='language', required=True)
    ja = commands.add_parser('japanese')
    ja.add_argument('--unidic', required=True, help='a UniDic in MeCab binary form (the dicdir of unidic-lite)')
    ja.add_argument('--words', required=True, help="misaki's data/ja_words.txt")
    ja.add_argument('--out', required=True)
    zh = commands.add_parser('chinese')
    zh.add_argument('--out', required=True)
    for command in (ja, zh):
        command.add_argument('--prefix', default='', help="the folder the part names its files in, such as 'voice/ja/'")
    arguments = parser.parse_args()
    files = japanese(arguments) if arguments.language == 'japanese' else chinese(arguments)
    print(json.dumps([entry(arguments.out, name, licence, arguments.prefix) for name, licence in files], indent=1, ensure_ascii=False))


if __name__ == '__main__':
    main()
