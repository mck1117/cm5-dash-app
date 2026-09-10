#!/bin/bash

MAIN_CAM=/dev/video2
REAR_CAM=/dev/video0
MIC=plughw:2,0
HDMI_AUDIO=plughw:0,0

OVERLAY_FPS=30
OVERLAY_HEIGHT=230
REAR_CAM_HEIGHT=250

v4l2-ctl -d $MAIN_CAM --set-ctrl=auto_exposure=1
v4l2-ctl -d $MAIN_CAM --set-ctrl=exposure_time_absolute=25

sleep 1

# Audio runs in its own process, not through ffmpeg. Putting the ALSA sink in the
# same ffmpeg that drives /dev/fb0 serialises them: a blocking snd_pcm_writei
# stalls the single transcode loop, the v4l2 inputs stop being dequeued, and the
# cameras overrun (corrupted buffers / "EOI missing"). alsaloop also resamples
# adaptively to absorb the drift between the USB mic clock and the HDMI i2s clock,
# which ffmpeg's alsa muxer does not do.
amixer -c 2 -q cset numid=3 60
alsaloop -C $MIC -P $HDMI_AUDIO -r 48000 -c 2 -f S16_LE -t 100000 -S 5 &
ALSALOOP_PID=$!
trap 'kill $ALSALOOP_PID 2>/dev/null' EXIT

ffmpeg \
  -f v4l2 -input_format mjpeg -framerate 30 -video_size 1920x1080 -thread_queue_size 64 -i $MAIN_CAM \
  -f rawvideo -pixel_format rgba -video_size 1920x$OVERLAY_HEIGHT -framerate $OVERLAY_FPS \
  -thread_queue_size 8 -i /tmp/stream_overlay \
  -f v4l2 -input_format mjpeg -framerate 30 -video_size 1920x1080 -thread_queue_size 64 -i $REAR_CAM \
  -filter_complex "
    [0:v]fps=30[cam];
    [1:v]vflip[overlay];
    [cam][overlay]overlay=0:H-$OVERLAY_HEIGHT[base];
    [2:v]fps=30,crop=1920:$REAR_CAM_HEIGHT:(iw-1920)/2:(ih-$REAR_CAM_HEIGHT)/2,hflip[rear];
    [base][rear]overlay=0:0[out]" \
  -map "[out]" \
  -pix_fmt rgb565le -f fbdev /dev/fb0
