#!/usr/bin/env python3
# A synthetic H.264 RTSP camera for tests/compositor_test.cpp ("uvc" suite, case E): rtsp://127.0.0.1:<port>/cam. Needs python3-gi and gir1.2-gst-rtsp-server-1.0.
import sys
import gi
gi.require_version("Gst", "1.0"); gi.require_version("GstRtspServer", "1.0")
from gi.repository import Gst, GstRtspServer, GLib
Gst.init(None)
srv = GstRtspServer.RTSPServer(); srv.set_service(sys.argv[1]); srv.set_address("127.0.0.1")
f = GstRtspServer.RTSPMediaFactory()
f.set_launch("( videotestsrc is-live=true pattern=ball ! video/x-raw,width=320,height=240,framerate=15/1 ! x264enc tune=zerolatency speed-preset=ultrafast key-int-max=15 bitrate=300 "
             "! video/x-h264,profile=baseline ! rtph264pay name=pay0 pt=96 config-interval=1 )")
f.set_shared(True)
srv.get_mount_points().add_factory("/cam", f); srv.attach(None)
GLib.MainLoop().run()
