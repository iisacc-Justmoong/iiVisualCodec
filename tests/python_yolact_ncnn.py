"""Exercise explicit instance-model input and failure budgets through Python."""
from pathlib import Path
import sys
import iivisualcodec as visual

def main():
    assert hasattr(visual, 'YolactInstanceNcnn'), 'Python instance inference is missing'
    model = visual.YolactNcnnModel()
    model.parameters, model.weights = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    model.input_blob, model.prototype_blob, model.location_blob = 'input.1', '619', '816'
    model.coefficients_blob, model.probabilities_blob = '818', '820'
    if len(sys.argv) > 3 and sys.argv[3]:
        assert sys.argv[3] == 'pnnx'
        model.input_blob, model.prototype_blob, model.location_blob = 'in0', '149', 'out0'
        model.coefficients_blob, model.probabilities_blob = 'out2', 'scores'
    model.mean = [123.68, 116.78, 103.94]; model.standard_deviation = [58.4, 57.12, 57.38]
    options = visual.YolactDecodeOptions()
    options.input_width = options.input_height = 550
    options.levels = [visual.YolactAnchorLevel(w, w, scale) for w, scale in
                      [(69, 24.), (35, 48.), (18, 96.), (9, 192.), (5, 384.)]]
    options.aspect_ratios = [1., .5, 2.]; options.square_anchors = True
    options.center_variance, options.size_variance = .1, .2
    options.score_threshold, options.iou_threshold, options.mask_threshold = .15, .5, .5
    options.max_objects, options.maximum_comparisons, options.maximum_mask_work = 100, 1000000, 50000000
    model.decoder = options
    pixels = bytes([60, 120, 190, 255] * (32 * 32))
    image = visual.Image(32, 32, pixels)
    backend = visual.YolactInstanceNcnn(model)
    result = backend.execute(image, tensor_bytes=1 << 30)
    assert isinstance(result, list) and image.rgba == pixels
    try:
        backend.execute(image, model_bytes=1, tensor_bytes=1 << 30)
    except ValueError:
        pass
    else:
        raise AssertionError('Python instance inference ignored the model budget')
    print('PYTHON_YOLACT_NCNN_OK')

if __name__ == '__main__': main()
