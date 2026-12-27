/*
 * jpeg_tensor.c
 *
 * Decodes one JPEG camera frame straight into the model's input tensor.
 *
 * The camera sends 320 x 240 JPEGs. The model wants a 256 x 256 RGB image stored as signed
 * 8-bit values. libjpeg shrinks the frame to 240 x 180 while decoding, which is cheaper than
 * decoding at full size and resizing afterwards. That image is centered in the tensor and the
 * leftover border is filled with gray, so the picture keeps its proportions.
 *
 * jpeg_to_tensor() returns 0 on success or one of the M55_STATUS_JPEG_* codes from m55_status.h.
 * The tensor pointer must be word-aligned and TENSOR_HEIGHT_PX * TENSOR_ROW_BYTES bytes long.
 */
#include <stdint.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdio.h>
#include "jpeglib.h"
#include "jpeg_tensor.h"
#include "m55_status.h"

/* The model input: 256 x 256 pixels, three bytes per pixel, rows stored one after the other. */
#define TENSOR_WIDTH_PX               256
#define TENSOR_HEIGHT_PX              256
#define RGB_BYTES_PER_PIXEL           3
#define WORD_SIZE_BYTES               4
#define TENSOR_ROW_BYTES              (TENSOR_WIDTH_PX * RGB_BYTES_PER_PIXEL)

/* libjpeg decodes the 320 x 240 frame at 6/8 scale, giving a 240 x 180 image. */
#define JPEG_SCALE_NUMERATOR          6
#define JPEG_SCALE_DENOMINATOR        8
#define SCALED_IMAGE_WIDTH_PX         240
#define SCALED_IMAGE_HEIGHT_PX        180

/* The scaled image sits in the middle of the tensor; these are the gray borders around it. */
#define IMAGE_LEFT_MARGIN_PX          ((TENSOR_WIDTH_PX  - SCALED_IMAGE_WIDTH_PX)  / 2)
#define IMAGE_TOP_MARGIN_PX           ((TENSOR_HEIGHT_PX - SCALED_IMAGE_HEIGHT_PX) / 2)
#define IMAGE_BOTTOM_MARGIN_PX        (TENSOR_HEIGHT_PX - IMAGE_TOP_MARGIN_PX - SCALED_IMAGE_HEIGHT_PX)

/* Every write into the tensor is a whole 32-bit word, so the sizes below are counted in words. */
#define SIDE_MARGIN_WORDS             (IMAGE_LEFT_MARGIN_PX * RGB_BYTES_PER_PIXEL / WORD_SIZE_BYTES)
#define IMAGE_ROW_WORDS               (SCALED_IMAGE_WIDTH_PX * RGB_BYTES_PER_PIXEL / WORD_SIZE_BYTES)
#define TOP_PADDING_WORDS             (IMAGE_TOP_MARGIN_PX * TENSOR_ROW_BYTES / WORD_SIZE_BYTES)
#define BOTTOM_PADDING_WORDS          (IMAGE_BOTTOM_MARGIN_PX * TENSOR_ROW_BYTES / WORD_SIZE_BYTES)

/*
 * Border color: gray 114 in every channel, stored the way the model reads pixels (value - 128).
 * 114 - 128 = -14, which is 0xF2 as a signed byte; four of them fill one 32-bit word.
 */
#define LETTERBOX_PADDING_WORD        0xF2F2F2F2u

/*
 * libjpeg produces unsigned bytes (0..255) but the model wants signed bytes (value - 128).
 * Flipping the top bit of a byte is the same as subtracting 128, so XOR with this mask converts
 * four pixel bytes at once.
 */
#define UINT8_TO_INT8_FLIP_MASK       0x80808080u

/* The word-at-a-time writes below only work if rows and margins are whole numbers of words. */
_Static_assert(sizeof(JSAMPLE) == 1, "needs 8-bit JPEG samples");
_Static_assert(((TENSOR_WIDTH_PX - SCALED_IMAGE_WIDTH_PX) % 2) == 0, "left and right margins must be equal");
_Static_assert(((IMAGE_LEFT_MARGIN_PX * RGB_BYTES_PER_PIXEL) % WORD_SIZE_BYTES) == 0, "side margin must be whole words");
_Static_assert(((SCALED_IMAGE_WIDTH_PX * RGB_BYTES_PER_PIXEL) % WORD_SIZE_BYTES) == 0, "image row must be whole words");

/*
 * libjpeg reports fatal errors by calling a function that must not return. We use setjmp/longjmp
 * to get back to jpeg_to_tensor() so it can clean up and return an error code.
 * The libjpeg error manager must stay the first member: libjpeg hands back a pointer to it and
 * abort_decode_on_libjpeg_error() casts that pointer to the whole structure.
 */
struct jpeg_error_context {
    struct jpeg_error_mgr libjpeg_error_mgr;
    jmp_buf               return_to_caller_on_error;
};

/* Called by libjpeg on a fatal error: jump back into jpeg_to_tensor(). */
static void abort_decode_on_libjpeg_error(j_common_ptr libjpeg_object)
{
    struct jpeg_error_context *context = (struct jpeg_error_context *)libjpeg_object->err;
    longjmp(context->return_to_caller_on_error, 1);
}

/* libjpeg's warning and trace messages are not wanted on the console. */
static void ignore_libjpeg_message(j_common_ptr libjpeg_object)
{
    (void)libjpeg_object;
}

int jpeg_to_tensor(const unsigned char *jpeg_data, unsigned long jpeg_size, int8_t *tensor, int dct_method)
{
    /*
     * One decoded RGB row, held as words so it can be copied a word at a time.
     * It is static so it lives in .bss (DTCM on this core) and not on the task stack.
     */
    static uint32_t decoded_row_words[IMAGE_ROW_WORDS];

    struct jpeg_decompress_struct decoder;
    struct jpeg_error_context     error_context;

    /* Install the error handlers; a fatal libjpeg error comes back to the setjmp below. */
    decoder.err = jpeg_std_error(&error_context.libjpeg_error_mgr);
    error_context.libjpeg_error_mgr.error_exit = abort_decode_on_libjpeg_error;
    error_context.libjpeg_error_mgr.output_message = ignore_libjpeg_message;
    if (setjmp(error_context.return_to_caller_on_error)) {
        jpeg_destroy_decompress(&decoder);
        return M55_STATUS_JPEG_LIBJPEG_ERROR;
    }

    /* Point libjpeg at the in-memory JPEG and read its header. */
    jpeg_create_decompress(&decoder);
    jpeg_mem_src(&decoder, jpeg_data, jpeg_size);
    if (jpeg_read_header(&decoder, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&decoder);
        return M55_STATUS_JPEG_BAD_HEADER;
    }

    /* Ask for RGB output at 6/8 scale, with the decoder quality chosen in jpeg_tensor.h. */
    decoder.out_color_space = JCS_RGB;
    decoder.dct_method = (J_DCT_METHOD)dct_method;
    decoder.do_fancy_upsampling = ML_JPEG_FANCY ? TRUE : FALSE;
    decoder.scale_num = JPEG_SCALE_NUMERATOR;
    decoder.scale_denom = JPEG_SCALE_DENOMINATOR;
    jpeg_start_decompress(&decoder);

    /* Refuse any frame that does not decode to exactly 240 x 180 RGB; the layout below assumes it. */
    if (decoder.output_width != SCALED_IMAGE_WIDTH_PX ||
        decoder.output_height != SCALED_IMAGE_HEIGHT_PX ||
        decoder.output_components != RGB_BYTES_PER_PIXEL) {
        jpeg_destroy_decompress(&decoder);
        return M55_STATUS_JPEG_UNEXPECTED_SIZE;
    }

    /* Fill the gray bands above and below the image. */
    uint32_t *top_padding = (uint32_t *)tensor;
    uint32_t *bottom_padding =
        (uint32_t *)(tensor + (IMAGE_TOP_MARGIN_PX + SCALED_IMAGE_HEIGHT_PX) * TENSOR_ROW_BYTES);
    for (int word_index = 0; word_index < TOP_PADDING_WORDS; word_index++) {
        top_padding[word_index] = LETTERBOX_PADDING_WORD;
    }
    for (int word_index = 0; word_index < BOTTOM_PADDING_WORDS; word_index++) {
        bottom_padding[word_index] = LETTERBOX_PADDING_WORD;
    }

    /*
     * Decode one row at a time and write each finished tensor row as: left gray margin,
     * the pixels converted to signed bytes, right gray margin.
     */
    for (int image_row = 0; image_row < SCALED_IMAGE_HEIGHT_PX; image_row++) {
        JSAMPROW scanline_destination[1] = { (JSAMPROW)decoded_row_words };
        jpeg_read_scanlines(&decoder, scanline_destination, 1);

        uint32_t *tensor_row =
            (uint32_t *)(tensor + (IMAGE_TOP_MARGIN_PX + image_row) * TENSOR_ROW_BYTES);
        uint32_t *image_pixels = tensor_row + SIDE_MARGIN_WORDS;
        uint32_t *right_margin = image_pixels + IMAGE_ROW_WORDS;

        for (int word_index = 0; word_index < SIDE_MARGIN_WORDS; word_index++) {
            tensor_row[word_index] = LETTERBOX_PADDING_WORD;
        }
        for (int word_index = 0; word_index < IMAGE_ROW_WORDS; word_index++) {
            image_pixels[word_index] = decoded_row_words[word_index] ^ UINT8_TO_INT8_FLIP_MASK;
        }
        for (int word_index = 0; word_index < SIDE_MARGIN_WORDS; word_index++) {
            right_margin[word_index] = LETTERBOX_PADDING_WORD;
        }
    }

    /* Let libjpeg release its buffers. */
    jpeg_finish_decompress(&decoder);
    jpeg_destroy_decompress(&decoder);
    return 0;
}
