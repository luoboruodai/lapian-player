#include "app/report/FilmText.h"
#if __has_include(<winrt/Windows.Media.Ocr.h>)
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#endif
namespace lapian::report {
bool ReadFilmText(const QImage &image, QVector<TextLine> *lines) {
#if __has_include(<winrt/Windows.Media.Ocr.h>)
  using namespace winrt::Windows;
  try {
    thread_local const auto engine = [] {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      return Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
    }();
    if (!engine)
      return false;
    const auto pixels = image.convertToFormat(QImage::Format_ARGB32);
    Storage::Streams::DataWriter bytes;
    bytes.WriteBytes(
        {pixels.constBits(), pixels.constBits() + pixels.sizeInBytes()});
    const auto bitmap = Graphics::Imaging::SoftwareBitmap::CreateCopyFromBuffer(
        bytes.DetachBuffer(), Graphics::Imaging::BitmapPixelFormat::Bgra8,
        pixels.width(), pixels.height());
    for (const auto &line : engine.RecognizeAsync(bitmap).get().Lines()) {
      QRectF bounds;
      for (const auto &word : line.Words()) {
        const auto b = word.BoundingRect();
        bounds = bounds.united(QRectF(b.X / image.width(), b.Y / image.height(),
                                      b.Width / image.width(),
                                      b.Height / image.height()));
      }
      lines->append({QString::fromWCharArray(line.Text().c_str()), bounds});
    }
    return true;
  } catch (const winrt::hresult_error &) {
    return false;
  }
#else
  Q_UNUSED(image);
  Q_UNUSED(lines);
  return false;
#endif
}
} // namespace lapian::report
