#!/bin/sh
# The session's default apps for pictures and documents (gnome-mimeapps.list), as GLib resolves them for every app that
# opens a file by its type: Files, the Camera's last photo, the Browser's downloads, Vibe's open_file, the shell's
# screenshot notification, xdg-open. On a made-up system with Debian's list beneath ours (GNOME's Image Viewer, eog,
# Evince and Papers first for these types), GNOME's viewers installed, and the Gallery and Documents:
#   - every type GNOME's Image Viewer (Loupe 51) opens is the Gallery's;
#   - every type Papers (49) opens is Documents', but TIFF (the Gallery's) and DjVu (Documents does not read it);
#   - each of our defaults is a type the app's own desktop file names (so Open With lists it too);
#   - the list names none of GNOME's viewers;
#   - without the Gallery and Documents, Debian's list still gives the types to GNOME's viewers.
# $1: the session's source directory
set -u
S=$1
A=$S/../apps
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail=0
ok() { echo "ok - $1"; }
no() { echo "not ok - $1"; fail=1; }

# org.gnome.Loupe.desktop's MimeType (loupe 51.2), and org.gnome.Papers.desktop's (papers 49.8)
LOUPE="image/apng image/bmp image/gif image/jp2 image/jpeg image/png image/qoi image/tiff image/x-jp2-codestream
image/vnd.microsoft.icon image/webp image/x-dds image/x-exr image/x-portable-anymap image/x-portable-bitmap
image/x-portable-graymap image/x-portable-pixmap image/x-qoi image/x-tga image/x-win-bitmap image/x-xbitmap
image/x-xpixmap image/svg+xml image/svg+xml-compressed image/avif image/heic image/jxl"
PAPERS="application/vnd.comicbook-rar application/vnd.comicbook+zip application/x-cb7 application/x-cbr application/x-cbt
application/x-cbz application/x-ext-cb7 application/x-ext-cbr application/x-ext-cbt application/x-ext-cbz
application/x-ext-djv application/x-ext-djvu image/vnd.djvu image/vnd.djvu+multipage application/pdf
application/x-bzpdf application/x-ext-pdf application/x-gzpdf application/x-xzpdf application/illustrator image/tiff"

D=$T/data/applications
mkdir -p "$D" "$T/config" "$T/home/config" "$T/home/data"
cp "$S/gnome-mimeapps.list" "$T/config/"
cp "$A/gallery/data/vibeos.Gallery.desktop.in" "$D/vibeos.Gallery.desktop"
cp "$A/documents/data/vibeos.Documents.desktop.in" "$D/vibeos.Documents.desktop"
# GLib takes an app as installed only when its Exec program is in PATH
mkdir -p "$T/bin"
for b in vibeos-gallery vibeos-documents; do printf '#!/bin/sh\n' > "$T/bin/$b"; chmod +x "$T/bin/$b"; done
desktop() {	# ID NAME TYPES
	printf '[Desktop Entry]\nType=Application\nName=%s\nExec=true %%U\nMimeType=%s;\n' "$2" "$(echo $3 | tr ' ' ';')" \
		> "$D/$1"
}
desktop org.gnome.Loupe.desktop "Image Viewer" "$LOUPE"
desktop org.gnome.Papers.desktop Papers "$PAPERS"
desktop org.gnome.eog.desktop "Eye of GNOME" "$LOUPE"
desktop org.gnome.Evince.desktop "Document Viewer" "$PAPERS"
# Debian's /usr/share/applications/gnome-mimeapps.list for these types: GNOME's viewers
{ echo '[Default Applications]'
  for t in $LOUPE; do echo "$t=org.gnome.Loupe.desktop;org.gnome.eog.desktop;"; done
  for t in $PAPERS; do echo "$t=org.gnome.Evince.desktop;org.gnome.Papers.desktop;"; done; } > "$D/gnome-mimeapps.list"

# the default app GLib gives TYPE in the session (its desktop name is GNOME), or "none"
default() {
	env -i HOME="$T/home" XDG_CURRENT_DESKTOP=GNOME XDG_CONFIG_HOME="$T/home/config" XDG_DATA_HOME="$T/home/data" \
		XDG_CONFIG_DIRS="$T/config" XDG_DATA_DIRS="$T/data" LC_ALL=C.UTF-8 PATH="$T/bin:$PATH" gio mime "$1" 2> /dev/null |
		sed -n 's/^Default application for .*: \(.*\)$/\1/p' | grep . || echo none
}
claims() {	# FILE TYPE: the desktop file names the type
	grep '^MimeType=' "$1" | tr ';=' '\n\n' | grep -qxF "$2"
}

bad=
for t in $LOUPE; do
	[ "$(default "$t")" = vibeos.Gallery.desktop ] || bad="$bad $t:$(default "$t")"
done
[ -z "$bad" ] && ok "every type of GNOME's Image Viewer opens in the Gallery" || no "not the Gallery's:$bad"
bad=
for t in $PAPERS; do
	case $t in
	image/tiff) want=vibeos.Gallery.desktop ;;
	*djv*) continue ;;
	*) want=vibeos.Documents.desktop ;;
	esac
	[ "$(default "$t")" = "$want" ] || bad="$bad $t:$(default "$t")"
done
[ -z "$bad" ] && ok "every type of Papers opens in Documents, TIFF in the Gallery (DjVu aside)" ||
	no "not Documents' or the Gallery's:$bad"

bad=
for line in $(sed -n 's/^\([^#[][^=]*\)=\(vibeos\.\(Gallery\|Documents\)\.desktop\);.*/\1=\2/p' "$S/gnome-mimeapps.list"); do
	claims "$D/${line#*=}" "${line%%=*}" || bad="$bad $line"
done
[ -z "$bad" ] && ok "each default is a type the app itself names" || no "a default the app does not name:$bad"
grep -v '^#' "$S/gnome-mimeapps.list" | grep -qE 'org\.gnome\.(Loupe|Papers|eog|Evince)' &&
	no "the list names one of GNOME's viewers" || ok "the list names none of GNOME's viewers"

rm "$D/vibeos.Gallery.desktop" "$D/vibeos.Documents.desktop"
[ "$(default image/jpeg)" = org.gnome.Loupe.desktop ] && [ "$(default application/pdf)" = org.gnome.Evince.desktop ] &&
	ok "without the Gallery and Documents, Debian's list as before" ||
	no "without our apps: image/jpeg $(default image/jpeg), application/pdf $(default application/pdf)"
exit $fail
