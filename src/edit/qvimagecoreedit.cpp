#include "qvimagecore.h"

#include <array>
#include <cmath>

#include <QFileInfo>
#include <QFuture>
#include <QImageWriter>
#include <QSaveFile>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>
#include <QtMath>

namespace {

constexpr int channelLevels = 256;
constexpr int linearToSrgbTableSize = 4096;
constexpr int minAdjustment = -100;
constexpr int maxAdjustment = 100;
constexpr qint64 parallelPixelThreshold = 1000000;

// Rec.709 linear-light luminance weights
constexpr qreal lumaWeightR = 0.2126;
constexpr qreal lumaWeightG = 0.7152;
constexpr qreal lumaWeightB = 0.0722;

using ChannelLut = std::array<uchar, channelLevels>;
using LinearLut = std::array<float, channelLevels>;

struct ToneCurves
{
    ChannelLut red{};
    ChannelLut green{};
    ChannelLut blue{};
};

// Exact IEC 61966-2-1 sRGB transfer functions
qreal srgbToLinear(qreal srgb)
{
    const qreal c = qBound(0.0, srgb, 1.0);
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

qreal linearToSrgb(qreal linear)
{
    const qreal c = qBound(0.0, linear, 1.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

const LinearLut &srgbToLinearTable()
{
    static const LinearLut table = []() {
        LinearLut lut{};
        for (int i = 0; i < channelLevels; ++i)
            lut[i] = static_cast<float>(srgbToLinear(i / 255.0));
        return lut;
    }();
    return table;
}

const std::array<uchar, linearToSrgbTableSize + 1> &linearToSrgbTable()
{
    static const std::array<uchar, linearToSrgbTableSize + 1> table = []() {
        std::array<uchar, linearToSrgbTableSize + 1> lut{};
        for (int i = 0; i <= linearToSrgbTableSize; ++i) {
            const qreal linear = static_cast<qreal>(i) / linearToSrgbTableSize;
            lut[i] = static_cast<uchar>(qBound(0, qRound(linearToSrgb(linear) * 255.0), 255));
        }
        return lut;
    }();
    return table;
}

inline uchar encodeLinearToSrgb(float linear)
{
    const float clamped = qBound(0.0f, linear, 1.0f);
    const int idx = static_cast<int>(clamped * linearToSrgbTableSize + 0.5f);
    return linearToSrgbTable()[idx];
}

// Smooth filmic S-curve contrast pivoted at exact mid-gray (128 / 255) so S(0)=0, S(pivot)=pivot,
// S(1)=1 without harsh linear clipping at highlights or shadows.
qreal applyFilmicContrast(qreal value, qreal contrastNorm)
{
    if (qFuzzyIsNull(contrastNorm))
        return value;

    constexpr qreal pivot = 128.0 / 255.0;
    const qreal v = qBound(0.0, value, 1.0);

    if (contrastNorm > 0.0) {
        // Normalized logistic S-curve
        const qreal k = contrastNorm * 5.0;
        const auto sig = [k, pivot](qreal x) { return 1.0 / (1.0 + std::exp(-k * (x - pivot))); };
        const qreal s0 = sig(0.0);
        const qreal s1 = sig(1.0);
        const qreal sp = sig(pivot);
        const qreal sv = sig(v);
        if (v <= pivot)
            return pivot * (sv - s0) / (sp - s0);
        return pivot + (1.0 - pivot) * (sv - sp) / (s1 - sp);
    }

    // Negative contrast: smooth compression toward mid-gray
    const qreal blend = -contrastNorm * 0.55;
    return v + (pivot - v) * blend;
}

// Soft highlight roll-off above 0.85 so exposure lifts preserve highlight gradations
qreal softClipHighlight(qreal linear)
{
    constexpr qreal knee = 0.85;
    if (linear <= knee)
        return qMax(0.0, linear);
    const qreal excess = linear - knee;
    const qreal headroom = 1.0 - knee;
    return knee + headroom * std::tanh(excess / headroom);
}

QByteArray imageFormatForPath(const QString &filePath)
{
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    if (suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpe")
        || suffix == QStringLiteral("jfif"))
        return QByteArrayLiteral("jpeg");
    return suffix.toUtf8();
}

int clampAdjustment(int value)
{
    return qBound(minAdjustment, value, maxAdjustment);
}

ToneCurves buildToneCurves(int brightness, int contrast, int warmth)
{
    // Modern photographic tone pipeline:
    // 1. Convert sRGB -> linear light.
    // 2. Apply exposure-style brightness (black-point preserving) + soft highlight shoulder.
    // 3. Apply luminance-preserving white-balance temperature gain (warmth) in linear light.
    // 4. Convert linear -> sRGB and apply filmic S-curve contrast pivoted at mid-gray.
    const qreal brightnessNorm = brightness / 100.0;
    const qreal contrastNorm = contrast / 100.0;
    const qreal warmthNorm = warmth / 100.0;

    // Photographic exposure gain (~±1.25 EV)
    const qreal exposureGain = std::pow(2.0, brightnessNorm * 1.25);

    // Luminance-preserving linear-light white-balance gains
    const qreal rawRedGain = std::pow(1.28, warmthNorm);
    const qreal rawBlueGain = std::pow(1.28, -warmthNorm);
    const qreal lumaNorm = lumaWeightR * rawRedGain + lumaWeightG + lumaWeightB * rawBlueGain;
    const qreal redGain = rawRedGain / lumaNorm;
    const qreal greenGain = 1.0 / lumaNorm;
    const qreal blueGain = rawBlueGain / lumaNorm;

    const auto mapChannel = [&](int level, qreal channelGain) -> uchar {
        qreal linear = srgbToLinear(level / 255.0);
        if (brightness != 0) {
            linear *= exposureGain;
            if (brightness > 0)
                linear = softClipHighlight(linear);
        }
        if (warmth != 0)
            linear = softClipHighlight(linear * channelGain);

        qreal srgb = linearToSrgb(linear);
        srgb = applyFilmicContrast(srgb, contrastNorm);
        return static_cast<uchar>(qBound(0, qRound(srgb * 255.0), 255));
    };

    ToneCurves curves;
    for (int level = 0; level < channelLevels; ++level) {
        curves.red[level] = mapChannel(level, redGain);
        curves.green[level] = mapChannel(level, greenGain);
        curves.blue[level] = mapChannel(level, blueGain);
    }
    return curves;
}

QRgb applyToneCurves(QRgb pixel, const ToneCurves &curves)
{
    return (pixel & 0xFF000000u) | (static_cast<QRgb>(curves.red[qRed(pixel)]) << 16)
            | (static_cast<QRgb>(curves.green[qGreen(pixel)]) << 8)
            | static_cast<QRgb>(curves.blue[qBlue(pixel)]);
}

QRgb applySaturation(QRgb pixel, const ToneCurves &curves, float satFactor,
                     const LinearLut &toLinear)
{
    const float r = toLinear[curves.red[qRed(pixel)]];
    const float g = toLinear[curves.green[qGreen(pixel)]];
    const float b = toLinear[curves.blue[qBlue(pixel)]];

    // Linear Rec.709 luminance
    const float luma = static_cast<float>(lumaWeightR) * r + static_cast<float>(lumaWeightG) * g
            + static_cast<float>(lumaWeightB) * b;

    // Vibrance-aware gamut protection when boosting saturation: gently taper boost on
    // already highly saturated pixels so skin tones and bright hues avoid harsh clipping.
    float effectiveSat = satFactor;
    if (satFactor > 1.0f) {
        const float maxC = qMax(r, qMax(g, b));
        const float minC = qMin(r, qMin(g, b));
        const float chroma = maxC - minC;
        const float protection = 1.0f - 0.35f * chroma;
        effectiveSat = 1.0f + (satFactor - 1.0f) * protection;
    }

    const float outR = luma + (r - luma) * effectiveSat;
    const float outG = luma + (g - luma) * effectiveSat;
    const float outB = luma + (b - luma) * effectiveSat;

    return (pixel & 0xFF000000u) | (static_cast<QRgb>(encodeLinearToSrgb(outR)) << 16)
            | (static_cast<QRgb>(encodeLinearToSrgb(outG)) << 8)
            | static_cast<QRgb>(encodeLinearToSrgb(outB));
}

} // namespace

QRect QVImageCore::clampCropRect(const QRect &pixelRect, const QSize &imageSize)
{
    return pixelRect.normalized().intersected(QRect(QPoint(0, 0), imageSize));
}

void QVImageCore::cropImage(const QRect &pixelRect)
{
    if (!currentFileDetails.isPixmapLoaded || currentFileDetails.isMovieLoaded)
        return;

    const QRect boundedRect = clampCropRect(pixelRect, loadedPixmap.size());
    if (boundedRect.isEmpty())
        return;

    loadedPixmap = loadedPixmap.copy(boundedRect);
    currentFileDetails.loadedPixmapSize = loadedPixmap.size();
    emit updateLoadedPixmapItem();
}

void QVImageCore::setLoadedPixmap(const QPixmap &pixmap)
{
    if (pixmap.isNull())
        return;

    loadedPixmap = pixmap;
    currentFileDetails.loadedPixmapSize = loadedPixmap.size();
}

QImage QVImageCore::applyAdjustments(const QImage &source, int brightness, int contrast,
                                     int saturation, int warmth)
{
    if (source.isNull())
        return source;

    brightness = clampAdjustment(brightness);
    contrast = clampAdjustment(contrast);
    saturation = clampAdjustment(saturation);
    warmth = clampAdjustment(warmth);

    if (brightness == 0 && contrast == 0 && saturation == 0 && warmth == 0)
        return source;

    const bool wasPremultiplied = source.format() == QImage::Format_ARGB32_Premultiplied;
    const bool opaque = !source.hasAlphaChannel();

    // Opaque images need no (un)premultiplication; keep RGB32 as-is.
    QImage result = source.convertToFormat(opaque ? QImage::Format_RGB32 : QImage::Format_ARGB32);

    const ToneCurves curves = buildToneCurves(brightness, contrast, warmth);
    const bool applySaturationToChannel = saturation != 0;
    const float satFactor =
            saturation >= 0 ? 1.0f + (saturation / 100.0f) * 0.85f : 1.0f + (saturation / 100.0f);
    const LinearLut &toLinear = srgbToLinearTable();
    // Ensure linear->sRGB table is initialized on the main thread before parallel scanlines
    if (applySaturationToChannel)
        (void)linearToSrgbTable();

    const int width = result.width();
    const int height = result.height();
    // Detach once on the main thread so worker threads only index raw scanline memory.
    uchar *bits = result.bits();
    const qsizetype bytesPerLine = result.bytesPerLine();
    const auto processRows = [bits, bytesPerLine, &curves, width, satFactor, &toLinear,
                              applySaturationToChannel](int firstRow, int lastRow) {
        for (int y = firstRow; y < lastRow; ++y) {
            auto *line = reinterpret_cast<QRgb *>(bits + static_cast<qsizetype>(y) * bytesPerLine);
            if (!applySaturationToChannel) {
                for (int x = 0; x < width; ++x)
                    line[x] = applyToneCurves(line[x], curves);
            } else {
                for (int x = 0; x < width; ++x)
                    line[x] = applySaturation(line[x], curves, satFactor, toLinear);
            }
        }
    };

    // Each thread works on distinct scanlines, so large images can be split safely.
    const int threadCount = qMin(QThread::idealThreadCount(), height);
    if (static_cast<qint64>(width) * height < parallelPixelThreshold || threadCount < 2) {
        processRows(0, height);
    } else {
        QList<QFuture<void>> futures;
        const int chunk = (height + threadCount - 1) / threadCount;
        for (int first = 0; first < height; first += chunk)
            futures.append(QtConcurrent::run(processRows, first, qMin(first + chunk, height)));
        for (auto &future : futures)
            future.waitForFinished();
    }

    if (wasPremultiplied)
        result = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    return result;
}

bool QVImageCore::savePixmapToFile(const QPixmap &pixmap, const QString &filePath,
                                   QString *errorString)
{
    if (pixmap.isNull()) {
        if (errorString)
            *errorString = tr("No image data to save.");
        return false;
    }

    QByteArray format = imageFormatForPath(filePath);
    if (format.isEmpty())
        format = QByteArrayLiteral("png");

    if (!QImageWriter::supportedImageFormats().contains(format)) {
        if (errorString)
            *errorString = tr("The image format is not supported for saving.");
        return false;
    }

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (errorString)
            *errorString = file.errorString();
        return false;
    }

    QImageWriter writer(&file, format);
    if (!writer.write(pixmap.toImage())) {
        if (errorString)
            *errorString = writer.errorString();
        file.cancelWriting();
        return false;
    }

    if (!file.commit()) {
        if (errorString)
            *errorString = file.errorString();
        return false;
    }

    return true;
}

bool QVImageCore::saveCopy(const QString &filePath, QString *errorString) const
{
    if (!currentFileDetails.isPixmapLoaded || currentFileDetails.isMovieLoaded) {
        if (errorString)
            *errorString = tr("No still image is loaded.");
        return false;
    }

    return savePixmapToFile(loadedPixmap, filePath, errorString);
}

bool QVImageCore::replaceCurrentFile(QString *errorString)
{
    return replaceCurrentFileWith(loadedPixmap, errorString);
}

bool QVImageCore::replaceCurrentFileWith(const QPixmap &pixmap, QString *errorString) const
{
    if (!currentFileDetails.isPixmapLoaded || currentFileDetails.isMovieLoaded) {
        if (errorString)
            *errorString = tr("No still image is loaded.");
        return false;
    }

    const QString filePath = currentFileDetails.fileInfo.absoluteFilePath();
    if (filePath.isEmpty()) {
        if (errorString)
            *errorString = tr("The current file has no valid path.");
        return false;
    }

    return savePixmapToFile(pixmap, filePath, errorString);
}

void QVImageCore::markCurrentFileSaved()
{
    const QString oldCacheKey =
            getPixmapCacheKey(currentFileDetails.fileInfo.absoluteFilePath(),
                              currentFileDetails.fileInfo.size(), getTargetColorSpace());
    QVImageCore::imageCache.remove(oldCacheKey);

    currentFileDetails.fileInfo.refresh();
    currentFileDetails.baseImageSize = loadedPixmap.size();
    currentFileDetails.loadedPixmapSize = loadedPixmap.size();
    // The saved pixels already contain the current rotation. Reset it so a
    // reload does not rotate the image a second time.
    currentRotation = 0;
    // Size/date sorting may have changed with the new file contents
    updateFolderInfo();
}
