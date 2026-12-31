// SPDX-License-Identifier: MIT
//! Small, optional AirDrop /Ask preview. Only the current GRLAIRH output is read.
use jpeg_decoder::{Decoder, PixelFormat};
use openjpeg_sys as jp;
use std::{ffi::CString, fs, io::BufReader, path::Path};

pub fn icon(path: &Path) -> Option<Vec<u8>> {
    let mut jpeg = Decoder::new(BufReader::new(fs::File::open(path).ok()?));
    jpeg.set_max_decoding_buffer_size(4 << 20);
    jpeg.read_info().ok()?;
    let info = jpeg.info()?;
    let longest = info.width.max(info.height) as u32;
    let dim = |n: u16| (n as u32 * 540 / longest.max(540)).max(1);
    let (w, h) = (dim(info.width), dim(info.height));
    jpeg.scale(w as u16, h as u16).ok()?;
    let pixels = jpeg.decode().ok()?;
    let src = jpeg.info()?;
    let stride = match src.pixel_format {
        PixelFormat::RGB24 => 3,
        PixelFormat::L8 => 1,
        _ => return None,
    };
    let out = tempfile::NamedTempFile::new().ok()?;
    let name = CString::new(out.path().as_os_str().as_encoded_bytes()).ok()?;
    let plane = jp::opj_image_cmptparm_t {
        dx: 1, dy: 1, w, h, x0: 0, y0: 0, prec: 8, bpp: 8, sgnd: 0,
    };
    // SAFETY: three 8-bit planes of w*h samples allocated by OpenJPEG.
    // The file and buffers live until encoding finishes. Release each handle
    // on both failure and success, before opening the file for reading.
    #[allow(unsafe_code)]
    let success = unsafe {
        let image = jp::opj_image_create(3, [plane; 3].as_mut_ptr(), jp::COLOR_SPACE::OPJ_CLRSPC_SRGB);
        if image.is_null() { return None; }
        (*image).x1 = w;
        (*image).y1 = h;
        for c in 0..3 {
            let data = (*(*image).comps.add(c)).data;
            for y in 0..h {
                for x in 0..w {
                    let row = y * src.height as u32 / h;
                    let col = x * src.width as u32 / w;
                    let i = (row * src.width as u32 + col) as usize;
                    *data.add((y * w + x) as usize) = pixels[i * stride + c % stride] as i32;
                }
            }
        }
        let codec = jp::opj_create_compress(jp::CODEC_FORMAT::OPJ_CODEC_JP2);
        if codec.is_null() {
            jp::opj_image_destroy(image);
            return None;
        }
        let mut params = std::mem::MaybeUninit::zeroed();
        jp::opj_set_default_encoder_parameters(params.as_mut_ptr());
        let mut params = params.assume_init();
        params.tcp_numlayers = 1;
        params.cp_disto_alloc = 1;
        params.tcp_rates[0] = 16.;
        params.tcp_mct = 1;
        params.numresolution = 1 + w.min(h).ilog2().min(5) as i32;
        let stream = jp::opj_stream_create_default_file_stream(name.as_ptr(), 0);
        let ok = !stream.is_null()
            && jp::opj_setup_encoder(codec, &mut params, image) != 0
            && jp::opj_start_compress(codec, image, stream) != 0
            && jp::opj_encode(codec, stream) != 0
            && jp::opj_end_compress(codec, stream) != 0;
        if !stream.is_null() { jp::opj_stream_destroy(stream); }
        jp::opj_destroy_codec(codec);
        jp::opj_image_destroy(image);
        ok
    };
    if !success { return None; }
    fs::read(out.path()).ok().filter(|b| !b.is_empty() && b.len() <= 96 * 1024)
}
