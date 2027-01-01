#!/bin/sh
# get_voice.sh - fetches transcribe.cpp (MIT), which turns speech into text on
# this computer, into the folder voice/ beside the programs. Without it, speech
# goes to the service in the settings.
#
#   sh get_voice.sh [FOLDER [ARCHIVE]]     ARCHIVE = already downloaded
#
# A speech model comes separately: any .gguf that transcribe.cpp reads, in the
# folder models/ beside the programs or where the settings say.
set -eu
V=0.6.0
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$here/voice}
case "$(uname -s) $(uname -m)" in
    Linux\ x86_64) n=linux-x86_64-cpu-vulkan
        sum=6c5825c73f98f7413c66450fabb31e9c3213434f9491356aa78e09ea8964da6d ;;
    Linux\ aarch64) n=linux-aarch64-cpu-vulkan
        sum=22f68478b923c78cb3a9bd2e7a014dc3f978397db81cffc379d47c53299184f4 ;;
    Darwin\ arm64) n=macos-arm64-metal
        sum=fd0449374270bf29e38669dbb503d9ab646b0ee6f04a6fff208f2e76c41bde2a ;;
    Darwin\ x86_64) n=macos-x86_64-cpu
        sum=0b5382a82b973c6d2bed58a6fb309af0eb863fc3296a220d5f548dc2c7c3967f ;;
    MSYS*x86_64|MINGW*x86_64|CYGWIN*x86_64) n=windows-x86_64-cpu-vulkan
        sum=d30604227513b5b6545544940806379b5d4e2349efd47265d4db6611cdab453f ;;
    *) echo "No speech library for this kind of computer: use a service (settings, Voice)." >&2
       exit 1 ;;
esac
sha() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -c1-64; }

mkdir -p "$dir"
file=${2:-$dir/download.tar.gz}
if [ $# -lt 2 ]; then
    curl=$here/curl
    [ -x "$curl" ] || curl=curl
    trap 'rm -f "$file"' EXIT
    echo "Fetching the speech library for $n ..."
    "$curl" -fL --retry 2 -o "$file" \
        "https://github.com/handy-computer/transcribe.cpp/releases/download/v$V/transcribe-native-$V-$n.tar.gz"
fi
if [ "$(sha "$file" | tr -d '\\')" != "$sum" ]; then
    echo "The download is not the expected file; nothing was installed." >&2
    exit 1
fi
tar -xzf - -C "$dir" --strip-components=1 < "$file"
echo "Installed in $dir"
