#include "image_codec.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <limits>

#include "game_automation/capability/util/com_apartment.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
using Microsoft::WRL::ComPtr;

namespace {
/// @brief 保留 HRESULT 供定位解码/编码错误，不把失败猜成特定图像格式问题。
void check(HRESULT hr, const char *stage, int code) {
  if (FAILED(hr))
    throw Error(code, code == ExitEnvironment ? "environment" : "capability",
                QString("%1 failed, HRESULT=0x%2").arg(stage).arg(quint32(hr), 8, 16, QChar('0')));
}

ComPtr<IWICImagingFactory> createFactory(int code) {
  ComPtr<IWICImagingFactory> factory;
  check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&factory)),
        "WIC factory", code);
  return factory;
}

Frame decodeFrame(IWICImagingFactory *factory, IWICBitmapDecoder *decoder, int code,
                  const QString &stage) {
  ComPtr<IWICBitmapFrameDecode> decoded;
  check(decoder->GetFrame(0, &decoded), (stage + " frame").toUtf8().constData(), code);
  ComPtr<IWICFormatConverter> converter;
  check(factory->CreateFormatConverter(&converter), "Pixel converter", code);
  check(converter->Initialize(decoded.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                              nullptr, 0, WICBitmapPaletteTypeCustom),
        "Convert BGRA", code);
  UINT width = 0, height = 0;
  check(converter->GetSize(&width, &height), "Image size", code);
  if (width == 0 || height == 0 || quint64(width) * height > 32 * 1024 * 1024)
    throw Error(code, code == ExitEnvironment ? "environment" : "capability",
                stage + " exceeds pixel budget or has empty size");
  Frame frame;
  frame.width = int(width);
  frame.height = int(height);
  frame.bgra.resize(qsizetype(width) * height * 4);
  check(converter->CopyPixels(nullptr, width * 4, UINT(frame.bgra.size()),
                              reinterpret_cast<BYTE *>(frame.bgra.data())),
        "Read pixels", code);
  return frame;
}
}  // namespace

Frame decodeImageFile(const QString &path) {
  ComApartment apartment;
  const auto factory = createFactory(ExitPackage);
  ComPtr<IWICBitmapDecoder> decoder;
  check(factory->CreateDecoderFromFilename(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr,
                                           GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder),
        "Read image", ExitPackage);
  return decodeFrame(factory.Get(), decoder.Get(), ExitPackage, "Image");
}

Frame decodeImageBytes(const QByteArray &bytes, const QString &stage) {
  ComApartment apartment;
  if (bytes.isEmpty()) throw Error(ExitEnvironment, "environment", stage + " is empty");
  if (quint64(bytes.size()) > std::numeric_limits<UINT>::max())
    throw Error(ExitEnvironment, "environment", stage + " exceeds 4 GiB");
  const auto factory = createFactory(ExitEnvironment);
  ComPtr<IWICStream> stream;
  check(factory->CreateStream(&stream), "WIC stream", ExitEnvironment);
  check(stream->InitializeFromMemory(
            reinterpret_cast<BYTE *>(const_cast<char *>(bytes.constData())), UINT(bytes.size())),
        "WIC memory stream", ExitEnvironment);
  ComPtr<IWICBitmapDecoder> decoder;
  check(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                         &decoder),
        stage.toUtf8().constData(), ExitEnvironment);
  return decodeFrame(factory.Get(), decoder.Get(), ExitEnvironment, stage);
}

void encodeImagePng(const Frame &frame, const QString &path) {
  ComApartment apartment;
  const auto factory = createFactory(ExitInternal);
  ComPtr<IWICStream> stream;
  check(factory->CreateStream(&stream), "WIC stream", ExitInternal);
  check(stream->InitializeFromFilename(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_WRITE),
        "Evidence file", ExitInternal);
  ComPtr<IWICBitmapEncoder> encoder;
  check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "PNG encoder",
        ExitInternal);
  check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "PNG initialize", ExitInternal);
  ComPtr<IWICBitmapFrameEncode> encoded;
  check(encoder->CreateNewFrame(&encoded, nullptr), "PNG frame", ExitInternal);
  check(encoded->Initialize(nullptr), "PNG frame initialize", ExitInternal);
  check(encoded->SetSize(frame.width, frame.height), "PNG size", ExitInternal);
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  check(encoded->SetPixelFormat(&format), "PNG pixel format", ExitInternal);
  if (format != GUID_WICPixelFormat32bppBGRA)
    throw Error(ExitInternal, "capability", "PNG encoder rejected BGRA format");
  check(encoded->WritePixels(frame.height, frame.width * 4, UINT(frame.bgra.size()),
                             reinterpret_cast<BYTE *>(const_cast<char *>(frame.bgra.constData()))),
        "PNG write", ExitInternal);
  check(encoded->Commit(), "PNG frame commit", ExitInternal);
  check(encoder->Commit(), "PNG commit", ExitInternal);
}
}  // namespace GameTest
