#!/bin/bash

MAIN_CAM=/dev/video2
REAR_CAM=/dev/video0
MIC=plughw:2,0
HDMI_AUDIO=plughw:0,0

OVERLAY_FPS=30
OVERLAY_HEIGHT=200
REAR_CAM_HEIGHT=250

v4l2-ctl -d $MAIN_CAM --set-ctrl=auto_exposure=1
v4l2-ctl -d $MAIN_CAM --set-ctrl=exposure_time_absolute=5

ffmpeg \
  -f v4l2 -input_format mjpeg -framerate 30 -video_size 1920x1080 -thread_queue_size 4 -i $MAIN_CAM \
  -f rawvideo -pixel_format rgba -video_size 1920x$OVERLAY_HEIGHT -framerate $OVERLAY_FPS \
  -thread_queue_size 8 -i /tmp/stream_overlay \
  -f v4l2 -input_format mjpeg -framerate 30 -video_size 1920x1080 -thread_queue_size 4 -i $REAR_CAM \
  -f alsa -thread_queue_size 1024 -i $MIC \
  -filter_complex "
    [0:v]fps=30[cam];
    [1:v]vflip[overlay];
    [cam][overlay]overlay=0:H-$OVERLAY_HEIGHT[base];
    [2:v]fps=30,crop=1920:$REAR_CAM_HEIGHT:(iw-1920)/2:(ih-$REAR_CAM_HEIGHT)/2,hflip[rear];
    [base][rear]overlay=0:0[out]" \
  -map "[out]" \
  -pix_fmt rgb565le -f fbdev /dev/fb0 \
  -map 3:a -ar 48000 -ac 2 -f alsa $HDMI_AUDIO
