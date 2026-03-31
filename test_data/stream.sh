#!/bin/bash

OVERLAY_FPS=30
OVERLAY_HEIGHT=100

ffmpeg \
  -f v4l2 -input_format mjpeg -framerate 30 -video_size 1280x720 -thread_queue_size 4 -i /dev/video0 \
  -f rawvideo -pixel_format rgba -video_size 1280x$OVERLAY_HEIGHT -framerate $OVERLAY_FPS \
  -thread_queue_size 8 -i /tmp/stream_overlay \
  -f lavfi -i anullsrc=r=44100:cl=stereo \
  -filter_complex "[0:v]fps=30[cam];[1:v]vflip[overlay];[cam][overlay]overlay=0:H-$OVERLAY_HEIGHT[out]" \
  -map "[out]" -map 2:a \
  -c:v libx264 -preset veryfast -tune zerolatency -b:v 2000k -maxrate 3000k -bufsize 6000k -pix_fmt yuv420p -g 60 \
  -c:a aac -b:a 128k \
  -shortest \
  -f flv rtmp://a.rtmp.youtube.com/live2/$KEY
