#!/bin/bash

OVERLAY_FPS=30
OVERLAY_HEIGHT=100

ffmpeg \
  -f v4l2 -input_format mjpeg -framerate 30 -video_size 1280x720 -thread_queue_size 4 -i /dev/video0 \
  -f rawvideo -pixel_format rgba -video_size 1280x$OVERLAY_HEIGHT -framerate $OVERLAY_FPS \
  -thread_queue_size 8 -i /tmp/stream_overlay \
  -filter_complex "[0:v]fps=30[cam];[1:v]vflip[overlay];[cam][overlay]overlay=0:H-$OVERLAY_HEIGHT[out]" \
  -map "[out]" \
  -pix_fmt rgb565le -f fbdev /dev/fb1
