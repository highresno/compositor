#pragma once

#include <QByteArray>
#include <QString>

#include <lcms2.h>

#include <algorithm>

// A small CMYK output profile for tests, made with Little CMS: inks mix as plain subtractive RGB would, but print a
// third duller, so saturated screen colors are out of its gamut and grays are in it.
namespace pe::testing {

namespace detail {
inline cmsHTRANSFORM& toLab() {
    static cmsHTRANSFORM t = cmsCreateTransform(cmsCreate_sRGBProfile(), TYPE_RGB_DBL, cmsCreateLab4Profile(nullptr), TYPE_Lab_DBL,
                                                INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE);
    return t;
}
inline cmsHTRANSFORM& toRgb() {
    static cmsHTRANSFORM t = cmsCreateTransform(cmsCreateLab4Profile(nullptr), TYPE_Lab_DBL, cmsCreate_sRGBProfile(), TYPE_RGB_DBL,
                                                INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE);
    return t;
}
// Inks to Lab: subtractive RGB, a third of the way to its own gray.
inline int printSampler(const cmsUInt16Number in[], cmsUInt16Number out[], void*) {
    const double c = in[0] / 65535.0, m = in[1] / 65535.0, y = in[2] / 65535.0, k = in[3] / 65535.0;
    double rgb[3] = {(1 - c) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k)};
    const double gray = (rgb[0] + rgb[1] + rgb[2]) / 3;
    for (double& v : rgb) v = v + (gray - v) / 3;
    cmsCIELab lab;
    cmsDoTransform(toLab(), rgb, &lab, 1);
    cmsFloat2LabEncodedV2(out, &lab);
    return 1;
}
// Lab to inks: the plain subtractive mix, gray component replaced by black.
inline int separateSampler(const cmsUInt16Number in[], cmsUInt16Number out[], void*) {
    cmsCIELab lab;
    cmsLabEncoded2FloatV2(&lab, in);
    double rgb[3];
    cmsDoTransform(toRgb(), &lab, rgb, 1);
    for (double& v : rgb) v = std::clamp(v, 0.0, 1.0);
    const double k = 1 - std::max({rgb[0], rgb[1], rgb[2]});
    for (int i = 0; i < 3; ++i) out[i] = cmsUInt16Number(std::lround(k >= 1 ? 0 : (1 - rgb[i] - k) / (1 - k) * 65535));
    out[3] = cmsUInt16Number(std::lround(k * 65535));
    return 1;
}
} // namespace detail

inline QByteArray cmykProfile(const char* name = "Test CMYK") {
    cmsHPROFILE profile = cmsCreateProfilePlaceholder(nullptr);
    cmsSetProfileVersion(profile, 2.1); // lut16 tables, which take a bare grid.
    cmsSetDeviceClass(profile, cmsSigOutputClass);
    cmsSetColorSpace(profile, cmsSigCmykData);
    cmsSetPCS(profile, cmsSigLabData);
    cmsMLU* description = cmsMLUalloc(nullptr, 1);
    cmsMLUsetASCII(description, "en", "US", name);
    cmsWriteTag(profile, cmsSigProfileDescriptionTag, description);
    cmsMLUfree(description);
    cmsWriteTag(profile, cmsSigMediaWhitePointTag, cmsD50_XYZ());

    cmsPipeline* print = cmsPipelineAlloc(nullptr, 4, 3);
    cmsStage* printTable = cmsStageAllocCLut16bit(nullptr, 9, 4, 3, nullptr);
    cmsStageSampleCLut16bit(printTable, detail::printSampler, nullptr, 0);
    cmsPipelineInsertStage(print, cmsAT_END, printTable);
    cmsWriteTag(profile, cmsSigAToB0Tag, print);
    cmsPipelineFree(print);

    cmsPipeline* separate = cmsPipelineAlloc(nullptr, 3, 4);
    cmsStage* separateTable = cmsStageAllocCLut16bit(nullptr, 17, 3, 4, nullptr);
    cmsStageSampleCLut16bit(separateTable, detail::separateSampler, nullptr, 0);
    cmsPipelineInsertStage(separate, cmsAT_END, separateTable);
    cmsWriteTag(profile, cmsSigBToA0Tag, separate);
    cmsWriteTag(profile, cmsSigBToA1Tag, separate);
    cmsPipelineFree(separate);

    cmsUInt32Number size = 0;
    cmsSaveProfileToMem(profile, nullptr, &size);
    QByteArray data(int(size), Qt::Uninitialized);
    cmsSaveProfileToMem(profile, data.data(), &size);
    cmsCloseProfile(profile);
    return data;
}

} // namespace pe::testing
