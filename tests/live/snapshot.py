"""Save a fixture window on the private Xvfb started by a live test."""
import os
import sys
from pathlib import Path

from PIL import Image
from Xlib import X, display


server = display.Display()
try:
    window = server.create_resource_object('window', int(sys.argv[1], 0))
    geom = window.get_geometry()
    pixels = window.get_image(0, 0, geom.width, geom.height, X.ZPixmap, 0xffffffff)
    Image.frombytes('RGB', (geom.width, geom.height), pixels.data, 'raw', 'BGRX').save(
        Path(os.environ['KOHIKO_TEST_SHOTS']) / (sys.argv[2] + '.png'))
finally:
    server.close()
