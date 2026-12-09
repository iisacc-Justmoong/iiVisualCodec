"""Verify separate instance masks through the owned Python values."""
import iivisualcodec as visual

def main():
    assert hasattr(visual, 'YolactInstanceDecoder'), 'Python instance decoder is missing'
    pixels = bytes([255, 255, 255, 0] + [255, 255, 255, 255] * 7)
    image = visual.Image(4, 2, pixels)
    data = visual.YolactTensorData()
    data.priors, data.classes = 2, 3
    data.prototype_width, data.prototype_height, data.prototype_channels = 2, 1, 1
    data.locations = [0.] * 8; data.coefficients = [8., -8.]
    data.probabilities = [.01, .90, .05, .01, .10, .91]; data.prototypes = [1., -1.]
    options = visual.YolactDecodeOptions()
    options.input_width = options.input_height = 4
    options.levels = [visual.YolactAnchorLevel(2, 1, 2.)]; options.aspect_ratios = [1.]
    options.center_variance, options.size_variance = .1, .2
    options.score_threshold, options.iou_threshold, options.mask_threshold = .25, .5, .5
    options.max_objects, options.maximum_comparisons, options.maximum_mask_work = 8, 100, 1000
    options.square_anchors = True
    result = visual.YolactInstanceDecoder().execute(image, data, options)
    assert len(result) == 2 and [value.class_id for value in result] == [1, 0]
    assert result[0].mask.width == 2 and result[1].mask.values[0] == 0
    assert result[1].mask.values[1] > 0 and image.rgba == pixels
    try:
        visual.YolactInstanceDecoder().execute(image, data, options, tensor_bytes=1)
    except ValueError:
        pass
    else:
        raise AssertionError('Python instance decoder ignored the tensor budget')

if __name__ == '__main__': main()
