import iivisualcodec as v
from pathlib import Path

cap = v.ImageExportFormatCapabilities().execute(v.Format.jpeg)
assert cap.writable and cap.matte and not cap.preserves_alpha
options = v.JpegExportPreset().execute(78, 0x123456)
assert options.quality == 78 and options.matte_rgb == 0x123456
try:
    v.ImageExportOptionValidator().execute(v.Format.png, 90, None)
    raise AssertionError("unsupported option accepted")
except ValueError:
    pass

pixels = bytes([255, 0, 0, 255, 0, 0, 0, 128])
image = v.Image(2, 1, pixels)
# Borrow the existing pixel span only for the synchronous encode.
quick = v.encode_png_fast(image)
assert quick.startswith(b"\x89PNG\r\n\x1a\n") and image.rgba == pixels
try:
    v.encode_png_fast(v.Image(2, 1, pixels[:-1]))
    raise AssertionError("truncated frame accepted")
except ValueError:
    pass
mask = v.Mask(2, 1, bytes([255, 128]))
options = v.ReliefOptions(1.0, 2.0)
canvas = v.CanvasOutlineExtrusion().execute(image, options)
selection = v.SelectionMaskExtrusion().execute(mask, options)
assert canvas.positions == selection.positions and len(canvas.indices) == 66

path = v.VectorPath()
path.width = path.height = 2
path.curve_steps = path.samples_per_axis = 1
path.contours = [v.PathContour((0, 0), [v.PathSegment((2, 0)), v.PathSegment((2, 2)), v.PathSegment((0, 2))])]
assert len(v.VectorPathExtrusion().execute(path, options).indices) > 0

obj = v.Object()
obj.class_id, obj.confidence, obj.box, obj.track_id, obj.mask = 1, 0.9, v.Box(0, 0, 2, 1), 4, mask
expanded = v.InstanceMaskExtractor().execute([obj], 2, 1)
assert expanded[0].mask.values == bytes([255, 128])
current = v.Object()
current.class_id, current.confidence, current.box = 1, 0.9, v.Box(0, 0, 2, 1)
associated = v.TemporalObjectAssociator().execute([obj], [current], 2, 1, 5, 0.1)
assert associated.objects[0].track_id == 4

samples = [v.ReframeSample(0, v.Box(0, 0, 2, 1)), v.ReframeSample(1000000000, None)]
assert len(v.AutoReframePathPlanner().execute(samples, 2, 1, v.ReframeOptions(1, 10))) == 2
focused = v.FocusAreaMaskEstimator().execute(image, v.Point(0, 0), v.FocusOptions(1, 1, 255))
assert focused.width == 2 and len(focused.values) == 2

panorama = v.Image(4, 2, bytes([32, 64, 96, 255]) * 8)
cube = v.PanoramaProjectionConverter().execute(panorama, v.PanoramaOptions(v.PanoramaTarget.cubemap, 2, 2))
assert len(cube.faces) == 6
restored = v.PanoramaProjectionConverter().execute(cube, v.PanoramaOptions(v.PanoramaTarget.equirectangular, 4, 2))
assert restored.width == 4 and restored.rgba == panorama.rgba

if hasattr(v, "MediaImportProbe"):
    streams = v.inspect_video_streams((Path(__file__).resolve().parents[1] / "resources/video/display-subtitle.mkv").read_bytes())
    assert streams == {"video": 1, "audio": 1, "subtitle": 1, "attachment": 0, "data": 0, "other": 0}
    import base64
    png = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jRZkAAAAASUVORK5CYII=")
    info = v.MediaImportProbe().execute(png)
    assert info["kind"] == "image" and info["width"] == 1 and info["height"] == 1

if hasattr(v, "SceneAssetExportPayloadBuilder"):
    triangle = v.Mesh()
    triangle.positions, triangle.indices = [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [0, 1, 2]
    node = v.Node()
    node.meshes = [0]
    scene = v.Scene()
    scene.meshes, scene.nodes = [triangle], [node]
    bundle = v.SceneAssetExportPayloadBuilder().execute(scene, v.AssetFormat.glb, "scene.glb")
    assert len(v.SceneAssetImportPayloadBuilder().execute(bundle).meshes) == 1
print("Python visual operation contracts passed")
