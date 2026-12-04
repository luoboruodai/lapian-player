#include "app/report/FilmText.h"
#import <Vision/Vision.h>

namespace lapian::report {
bool ReadFilmText(const QImage &image, QVector<TextLine> *lines) {
  @autoreleasepool {
    CGImageRef cg = image.toCGImage();
    if (!cg)
      return false;
    VNImageRequestHandler *handler =
        [[VNImageRequestHandler alloc] initWithCGImage:cg options:@{}];
    CGImageRelease(cg);
    VNRecognizeTextRequest *request = [VNRecognizeTextRequest new];
    request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
    request.usesLanguageCorrection = NO;
    request.recognitionLanguages = @[ @"en-US", @"zh-Hans" ];
    request.minimumTextHeight = 0.009;
    if (![handler performRequests:@[ request ] error:nil])
      return false;
    for (VNRecognizedTextObservation *match in request.results) {
      VNRecognizedText *best = [match topCandidates:1].firstObject;
      if (!best || best.confidence < 0.45f)
        continue;
      const CGRect b = match.boundingBox;
      lines->append({QString::fromNSString(best.string),
                     QRectF(b.origin.x, 1. - CGRectGetMaxY(b), b.size.width,
                            b.size.height)});
    }
    return true;
  }
}
} // namespace lapian::report
