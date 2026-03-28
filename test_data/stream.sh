#!/bin/bash

OVERLAY_FPS=30
OVERLAY_HEIGHT=100

ffmpeg \
  -re \
  -stream_loop -1 -i ~/downscaled.mp4 \
  -f rawvideo -pixel_format rgba -video_size 1280x$OVERLAY_HEIGHT -framerate $OVERLAY_FPS \
  -i /tmp/stream_overlay \
  -filter_complex "[1:v]vflip[overlay];[0:v][overlay]overlay=0:H-$OVERLAY_HEIGHT[out]" \
  -map "[out]" -map 0:a \
  -c:v libx264 -preset veryfast -b:v 500k -maxrate 2000k -bufsize 4000k -pix_fmt yuv420p -g 60 -crf 26 \
  -c:a aac -b:a 160k -ar 44100 \
  -f flv rtmp://a.rtmp.youtube.com/live2/$KEY
