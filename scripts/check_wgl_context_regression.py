"""Run with q_render_soco_doc --python in a fresh process for each WGL capture."""
import hashlib
import os
import traceback

import renderdoc as rd


def check_capture(path, log):
    capture = rd.OpenCaptureFile()
    controller = None
    try:
        status = capture.OpenFile(path, "", None)
        if status != rd.ResultCode.Succeeded:
            raise RuntimeError(str(status))
        status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
        if status != rd.ResultCode.Succeeded:
            raise RuntimeError(str(status))
        controller.SetFrameEvent(controller.GetRootActions()[-1].eventId, True)
        seed = 5
        pixels = bytearray()
        for _ in range(512 * 512 * 4):
            seed = (seed * 1664525 + 1013904223) & 0xffffffff
            pixels.append(seed >> 24)
        buffers = [b.resourceId for b in controller.GetBuffers() if b.length == len(pixels)]
        textures = [t.resourceId for t in controller.GetTextures() if (t.width, t.height) == (512, 512)]
        if len(buffers) != 2 or len(textures) != 1:
            raise RuntimeError("Unexpected resources: {} {}".format(buffers, textures))
        for resource in buffers + textures:
            if resource in buffers:
                raw = bytes(controller.GetBufferData(resource, 0, 0))
            else:
                raw = bytes(controller.GetTextureData(resource, rd.Subresource()))
            print(resource, len(raw), hashlib.sha256(raw).hexdigest(), file=log)
            if raw != pixels:
                raise RuntimeError("Initial content mismatch for {}".format(resource))
    finally:
        if controller:
            controller.Shutdown()
        capture.Shutdown()


with open(os.environ["WGL_TEST_LOG"], "w", encoding="utf8") as log:
    try:
        check_capture(os.environ["WGL_TEST_CAPTURE"], log)
        print("PASS", file=log)
    except Exception:
        traceback.print_exc(file=log)
raise SystemExit
