/* Windows Imaging Component decoder for external PNG texture replacements.
 * Kept separate from pc_texture.c to isolate Win32 declarations from the PS2 SDK shims. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <wincodec.h>
#include <objbase.h>

#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pc_png_decode.h"

/* Load PNG replacements through Windows Imaging Component (WIC). The first prototype keeps
 * the original logical dimensions so texture coordinates and UV behavior remain unchanged. */
int pcPngDecodeRgba(const char* path, unsigned char** rgba_out,
                           unsigned int* width_out, unsigned int* height_out)
{
    HRESULT hr;
    int com_initialized = 0;
    int result = -1;
    int wide_length;
    WCHAR* wide_path = NULL;
    IWICImagingFactory* factory = NULL;
    IWICBitmapDecoder* decoder = NULL;
    IWICBitmapFrameDecode* frame = NULL;
    IWICFormatConverter* converter = NULL;
    UINT width = 0, height = 0, stride, bytes;
    DWORD attributes;
    unsigned char* pixels = NULL;

    if (path == NULL || rgba_out == NULL || width_out == NULL || height_out == NULL)
        return -1;

    *rgba_out = NULL;
    *width_out = *height_out = 0;

    wide_length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (wide_length <= 0)
        goto done;
    wide_path = (WCHAR*)malloc((size_t)wide_length * sizeof(WCHAR));
    if (wide_path == NULL)
        goto done;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide_path, wide_length) <= 0)
        goto done;

    /* Avoid COM/WIC initialization for the usual case where no replacement exists. */
    attributes = GetFileAttributesW(wide_path);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        result = 0;
        goto done;
    }

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr))
        com_initialized = 1;
    else if (hr != RPC_E_CHANGED_MODE)
        goto done;

    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IWICImagingFactory, (void**)&factory);
    if (FAILED(hr))
        goto done;

    hr = IWICImagingFactory_CreateDecoderFromFilename(
        factory, wide_path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr)) {
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
            hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
            result = 0; /* no replacement file: use the original TIM2 texture */
        goto done;
    }

    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (FAILED(hr))
        goto done;
    hr = IWICBitmapFrameDecode_GetSize(frame, &width, &height);
    if (FAILED(hr) || width == 0 || height == 0 || width > 2048 || height > 2048)
        goto done;

    hr = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    if (FAILED(hr))
        goto done;
    hr = IWICFormatConverter_Initialize(
        converter, (IWICBitmapSource*)frame, &GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr))
        goto done;

    stride = width * 4u;
    bytes = stride * height;
    pixels = (unsigned char*)malloc(bytes);
    if (pixels == NULL)
        goto done;
    hr = IWICBitmapSource_CopyPixels((IWICBitmapSource*)converter, NULL, stride, bytes, pixels);
    if (FAILED(hr))
        goto done;

    *rgba_out = pixels;
    *width_out = width;
    *height_out = height;
    pixels = NULL;
    result = 1;

done:
    free(pixels);
    free(wide_path);
    if (converter != NULL) IWICFormatConverter_Release(converter);
    if (frame != NULL) IWICBitmapFrameDecode_Release(frame);
    if (decoder != NULL) IWICBitmapDecoder_Release(decoder);
    if (factory != NULL) IWICImagingFactory_Release(factory);
    if (com_initialized) CoUninitialize();
    return result;
}

