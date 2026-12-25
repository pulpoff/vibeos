#!/bin/sh
# make-samples.sh DIR: small photos, videos and sounds made with GStreamer's test sources, for the fake backend's
# media chat (VIBEGRAM_FAKE_MEDIA_DIR, the names its sample_list has). One an encoder is missing for is left out, and
# the fake backend leaves its message out. Exits 77 (skipped) without gst-launch-1.0.
set -u
D=$1
command -v gst-launch-1.0 > /dev/null || { echo "make-samples: skipped: no gst-launch-1.0"; exit 77; }
mkdir -p "$D"
has () { gst-inspect-1.0 --exists "$1"; }
mk () {
	OUT=$1
	shift
	[ -s "$D/$OUT" ] && return 0
	gst-launch-1.0 -q "$@" > /dev/null 2>&1 || rm -f "$D/$OUT"
}
# the photos: big, very big, very tall, tiny, and a PNG
mk photo-2560x1440.jpg videotestsrc num-buffers=1 pattern=smpte ! video/x-raw,width=2560,height=1440 ! \
	jpegenc ! filesink location="$D/photo-2560x1440.jpg"
mk photo-6000x4000.jpg videotestsrc num-buffers=1 pattern=pinwheel ! video/x-raw,width=6000,height=4000 ! \
	jpegenc quality=50 ! filesink location="$D/photo-6000x4000.jpg"
mk photo-tall-1080x5000.jpg videotestsrc num-buffers=1 pattern=bar ! video/x-raw,width=1080,height=5000 ! \
	jpegenc ! filesink location="$D/photo-tall-1080x5000.jpg"
mk photo-1200x900.png videotestsrc num-buffers=1 pattern=circular ! video/x-raw,width=1200,height=900 ! \
	pngenc ! filesink location="$D/photo-1200x900.png"
mk photo-tiny-90.jpg videotestsrc num-buffers=1 pattern=ball ! video/x-raw,width=90,height=90 ! \
	jpegenc ! filesink location="$D/photo-tiny-90.jpg"
# the videos: H.264 in MP4 with its index first (as Telegram's streamable ones) and at the end, a long 1080p one,
# VP8 in WebM, a GIF (no sound) and a round video message
H264=
if has x264enc; then
	H264="x264enc speed-preset=ultrafast key-int-max=15 bitrate=600 ! video/x-h264,profile=constrained-baseline"
elif has openh264enc; then
	H264="openh264enc ! video/x-h264,profile=constrained-baseline"
fi
AAC=
if has avenc_aac; then
	AAC="avenc_aac"
elif has fdkaacenc; then
	AAC="fdkaacenc"
elif has voaacenc; then
	AAC="voaacenc"
fi
if [ -n "$H264" ]; then
	for f in video-h264.mp4:true video-h264-moov-end.mp4:false; do
		NAME=${f%%:*} FAST=${f##*:}
		if [ -n "$AAC" ]; then
			# shellcheck disable=SC2086
			mk "$NAME" videotestsrc num-buffers=120 pattern=ball ! video/x-raw,width=640,height=360,framerate=30/1 ! \
				$H264 ! h264parse ! mp4mux faststart=$FAST name=m ! filesink location="$D/$NAME" \
				audiotestsrc num-buffers=172 ! audioconvert ! $AAC ! aacparse ! m.
		else
			# shellcheck disable=SC2086
			mk "$NAME" videotestsrc num-buffers=120 pattern=ball ! video/x-raw,width=640,height=360,framerate=30/1 ! \
				$H264 ! h264parse ! mp4mux faststart=$FAST ! filesink location="$D/$NAME"
		fi
	done
	# a long one, of noise (it does not compress): at 150 kB/s (run-ui.sh) its 3.7 MB download is slower than it plays
	# shellcheck disable=SC2086
	mk video-1080.mp4 videotestsrc num-buffers=600 pattern=snow ! video/x-raw,width=1920,height=1080,framerate=30/1 ! \
		$(echo "$H264" | sed 's/bitrate=600/bitrate=1500/') ! h264parse ! mp4mux faststart=true ! \
		filesink location="$D/video-1080.mp4"
	# shellcheck disable=SC2086
	mk gif.mp4 videotestsrc num-buffers=60 pattern=smpte ! video/x-raw,width=480,height=270,framerate=30/1 ! \
		$H264 ! h264parse ! mp4mux faststart=true ! filesink location="$D/gif.mp4"
	# shellcheck disable=SC2086
	mk round.mp4 videotestsrc num-buffers=60 pattern=circular ! video/x-raw,width=384,height=384,framerate=30/1 ! \
		$H264 ! h264parse ! mp4mux faststart=true ! filesink location="$D/round.mp4"
fi
if has vp8enc && has webmmux; then
	mk video.webm videotestsrc num-buffers=90 pattern=snow ! video/x-raw,width=480,height=270,framerate=30/1 ! \
		vp8enc deadline=1 ! webmmux name=m ! filesink location="$D/video.webm" \
		audiotestsrc num-buffers=130 ! audioconvert ! audioresample ! opusenc ! m.
fi
# the sounds: a voice message (Opus in Ogg, as Telegram's) and a song
mk voice.ogg audiotestsrc num-buffers=100 freq=440 ! audioconvert ! audioresample ! \
	audio/x-raw,rate=48000,channels=1 ! opusenc ! oggmux ! filesink location="$D/voice.ogg"
if has lamemp3enc; then
	mk audio.mp3 audiotestsrc num-buffers=100 freq=660 ! audioconvert ! lamemp3enc ! \
		filesink location="$D/audio.mp3"
fi
ls "$D"
