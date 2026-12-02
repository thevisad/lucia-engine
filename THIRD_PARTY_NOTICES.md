# Third-party notices

## Open Engine

Lucia Engine shares its foundation with [Open Engine](https://openengine.dev/) and follows its own creative and technical direction. Portions originating from Open Engine retain the following MIT copyright and license notice.

Source: [Game-Crafters-Guild/OpenEngine](https://github.com/Game-Crafters-Guild/OpenEngine).

```text
MIT License

Copyright (c) 2026 Gamecrafters Guild Limited and contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Godot Engine

Lucia Engine's visual shader and lightmap-baking work includes adaptations and references from [Godot Engine](https://github.com/godotengine/godot). Godot's 2D implementation also serves as a design reference.

Godot Engine is licensed under the MIT License. Its [copyright and license notice](Packages/lightmap-baking/Licenses/Godot-MIT.txt) is included with the lightmap-baking package. See the [lightmap-baking adaptation notice](Packages/lightmap-baking/Licenses/NOTICE.txt) and [visual shader license metadata](cmake/ports/godot-visual-shader-upstream/portfile.cmake) for component-specific references.

## Speech: the readers of Japanese and Mandarin

The Speech module reads text as misaki reads it for Kokoro, in C++ written after these projects' rules (`Engine/Modules/Speech/Source/Japanese*`, `Chinese*`, `MandarinPhonemes*`). The language files a voice part ships, made by `Tools/Scripts/voice_languages.py`, are their data. No code of theirs is compiled in.

| Project | What is used | License |
|---|---|---|
| [misaki](https://github.com/hexgrad/misaki) (hexgrad) | Its Japanese and Chinese rules, its kana table and its Japanese word list | Apache-2.0 |
| [MeCab](https://taku910.github.io/mecab/) | Its way of cutting text with a dictionary in its binary form | BSD-3-Clause (below) |
| [cutlet](https://github.com/polm/cutlet) (Paul O'Leary McCann) | Kana to sounds, as misaki adapted it | MIT |
| [Convert-Numbers-to-Japanese](https://github.com/Greatdane/Convert-Numbers-to-Japanese) (Greatdane) | Numbers in kana, as misaki copied it | MIT |
| [UniDic](https://clrd.ninjal.ac.jp/unidic/) 2.1.2, by [unidic-lite](https://github.com/polm/unidic-lite) | The Japanese dictionary, cut to the pronunciations | BSD-3-Clause |
| [jieba](https://github.com/fxsjy/jieba) (Sun Junyi) | Its way of cutting words, its dictionary and its word model | MIT |
| [pypinyin](https://github.com/mozillazg/python-pinyin) (mozillazg) | Its readings of characters and phrases, and its phrase matching | MIT |
| [cn2an](https://github.com/Ailln/cn2an) (Ailln) | Numbers in Chinese numerals | MIT |
| [pinyin-to-ipa](https://github.com/stefantaubert/pinyin-to-ipa) (Stefan Taubert) | Each syllable's phonemes, as misaki adapted it | MIT |

```text
MeCab: Copyright (c) 2001-2008, Taku Kudo; Copyright (c) 2004-2008, Nippon Telegraph and Telephone Corporation.
UniDic: Copyright (c) 2011-2017, The UniDic Consortium.
All rights reserved.

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
following conditions are met:

 * Redistributions of source code must retain the above copyright notice, this list of conditions and the following
   disclaimer.
 * Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
   disclaimer in the documentation and/or other materials provided with the distribution.
 * Neither the name of the copyright holders nor the names of their contributors may be used to endorse or promote
   products derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

The MIT projects' notices are the MIT License text above, with each project's own copyright line.

Other third-party components retain their respective licenses and notices included with their source.
