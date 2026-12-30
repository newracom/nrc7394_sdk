#!/bin/sh
# setting.html -> setting_html_bin.h: the page's bytes as a C array, so that
# web_service.c sends it from flash and never holds it in RAM. Run by the
# Makefile; compare content so checkout timestamps cannot leave a stale page.
set -e
dir=$(dirname "$0")
src="$dir/setting.html"
out="$dir/setting_html_bin.h"
{
	echo "/* Generated from setting.html by gen_setting_html.sh: do not edit. */"
	od -An -v -tx1 "$src" | sed -e 's/ \([0-9a-f][0-9a-f]\)/0x\1,/g'
} > "$out.tmp"
if [ -f "$out" ] && cmp -s "$out.tmp" "$out"; then
	rm "$out.tmp"
else
	mv "$out.tmp" "$out"
fi
