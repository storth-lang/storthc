set -eu

bin=$(command -v storthc || true)
[ -n "$bin" ] || bin="$HOME/.local/storth/bin/storthc"
if [ ! -x "$bin" ]; then
    echo "storthc not found, run ./nob install first" >&2
    exit 1
fi

syntax="${XDG_DATA_HOME:-$HOME/.local/share}/org.kde.syntax-highlighting/syntax"
config="${XDG_CONFIG_HOME:-$HOME/.config}/kate/lspclient"
mkdir -p "$syntax" "$config"

cat > "$syntax/storth.xml" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE language>
<language name="Storth" section="Sources" version="1" kateversion="5.79" extensions="*.st" mimetype="" priority="10">
  <highlighting>
    <list name="keywords">
      <item>fn</item><item>return</item><item>if</item><item>else</item><item>while</item><item>for</item>
      <item>defer</item><item>break</item><item>continue</item><item>static</item><item>union</item>
      <item>impl</item><item>struct</item><item>enum</item><item>pub</item><item>extern</item><item>using</item>
      <item>trait</item><item>enum_flag</item><item>tag_union</item><item>type_info</item><item>noreturn</item>
      <item>cast</item><item>sizeof</item><item>align_of</item><item>type_of</item><item>case</item>
      <item>goto</item><item>label</item><item>default</item><item>where</item><item>self</item><item>xx</item>
      <item>not</item><item>and</item><item>or</item><item>inline</item><item>const</item><item>co</item>
      <item>yield</item>
    </list>
    <list name="types">
      <item>i8</item><item>i16</item><item>i32</item><item>i64</item><item>u8</item><item>u16</item>
      <item>u32</item><item>u64</item><item>f32</item><item>f64</item><item>f128</item><item>bool</item>
      <item>char</item><item>string</item><item>void</item><item>any</item><item>va_list</item>
      <item>Location</item><item>Self</item><item>Co</item><item>CoTask</item>
    </list>
    <list name="constants">
      <item>true</item><item>false</item><item>null</item>
    </list>
    <contexts>
      <context name="Normal" attribute="Normal" lineEndContext="#stay">
        <DetectSpaces/>
        <Detect2Chars attribute="Comment" context="LineComment" char="/" char1="/"/>
        <Detect2Chars attribute="Comment" context="BlockComment" char="/" char1="*" beginRegion="comment"/>
        <DetectChar attribute="String" context="String" char="&quot;"/>
        <RegExpr attribute="Char" context="#stay" String="'(\\x[0-9a-fA-F]{2}|\\.|[^'\\])'"/>
        <RegExpr attribute="Directive" context="#stay" String="[#@][A-Za-z_]\w*"/>
        <keyword attribute="Keyword" context="#stay" String="keywords"/>
        <keyword attribute="Type" context="#stay" String="types"/>
        <keyword attribute="Constant" context="#stay" String="constants"/>
        <RegExpr attribute="Function" context="#stay" String="\b[A-Za-z_]\w*(?=\s*\()"/>
        <RegExpr attribute="Constant" context="#stay" String="\b[A-Z][A-Z0-9_]+\b"/>
        <RegExpr attribute="Type" context="#stay" String="(\$[A-Za-z_]\w*|\b[A-Z]\w*[a-z]\w*\b)"/>
        <DetectIdentifier/>
        <RegExpr attribute="Number" context="#stay" String="\b(0[xX][0-9a-fA-F_]+|0[bB][01_]+|0[oO][0-7_]+|\d[\d_]*(\.\d[\d_]*)?([eE][-+]?\d+)?)\b"/>
        <DetectChar attribute="Normal" context="#stay" char="{" beginRegion="brace"/>
        <DetectChar attribute="Normal" context="#stay" char="}" endRegion="brace"/>
      </context>
      <context name="LineComment" attribute="Comment" lineEndContext="#pop">
        <IncludeRules context="##Comments"/>
      </context>
      <context name="BlockComment" attribute="Comment" lineEndContext="#stay">
        <Detect2Chars attribute="Comment" context="#pop" char="*" char1="/" endRegion="comment"/>
        <IncludeRules context="##Comments"/>
      </context>
      <context name="String" attribute="String" lineEndContext="#pop">
        <RegExpr attribute="Escape" context="#stay" String="\\(x[0-9a-fA-F]{2}|.)"/>
        <RegExpr attribute="Escape" context="#stay" String="\{[^{}&quot;]*\}"/>
        <DetectChar attribute="String" context="#pop" char="&quot;"/>
      </context>
    </contexts>
    <itemDatas>
      <itemData name="Normal" defStyleNum="dsNormal"/>
      <itemData name="Keyword" defStyleNum="dsKeyword"/>
      <itemData name="Type" defStyleNum="dsDataType"/>
      <itemData name="Constant" defStyleNum="dsConstant"/>
      <itemData name="Function" defStyleNum="dsFunction"/>
      <itemData name="Directive" defStyleNum="dsPreprocessor"/>
      <itemData name="Number" defStyleNum="dsDecVal"/>
      <itemData name="String" defStyleNum="dsString"/>
      <itemData name="Char" defStyleNum="dsChar"/>
      <itemData name="Escape" defStyleNum="dsSpecialChar"/>
      <itemData name="Comment" defStyleNum="dsComment"/>
    </itemDatas>
  </highlighting>
  <general>
    <comments>
      <comment name="singleLine" start="//"/>
      <comment name="multiLine" start="/*" end="*/" region="comment"/>
    </comments>
    <keywords casesensitive="1"/>
  </general>
</language>
XML

python3 - "$config/settings.json" "$bin" <<'PY'
import json
import os
import sys

path, binary = sys.argv[1], sys.argv[2]
data = {}
if os.path.exists(path):
    with open(path) as f:
        text = f.read()
    if text.strip():
        try:
            data = json.loads(text)
        except ValueError as error:
            sys.exit(f"{path} is not valid JSON, left untouched: {error}")

data.setdefault("servers", {})["storth"] = {
    "highlightingModeRegex": "^Storth$",
    "servers": {
        "storthc": {
            "command": [binary, "lsp"],
            "rootIndicationFileNames": [".git"],
        }
    },
}

with open(path, "w") as f:
    json.dump(data, f, indent=4)
    f.write("\n")
PY

echo "Installed Storth for Kate using $bin"
