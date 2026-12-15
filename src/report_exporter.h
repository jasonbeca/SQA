#pragma once

#include <QString>
#include <vector>
#include <optional>
#include <cstdint>
#include "stream_views.h"
#include "decoded_picture_view.h"
#include "core/sample_plane.h"

namespace sqa {

struct StreamReportData {
    QString streamPath;
    unsigned width{0};
    unsigned height{0};
    unsigned bitDepth{8};
    unsigned profileId{0x30};
    unsigned lcuSize{64};
    std::vector<StreamFrameItem> frames;
    const std::vector<DecodedPictureView>* decodedPictures{nullptr};
};

class ReportExporter {
public:
    // Export frame-by-frame and summary stream statistics to CSV
    static bool exportCsvReport(const QString& filePath, const StreamReportData& data, QString* errorMessage = nullptr);

    // Export standalone interactive HTML report with summary cards and SVG bitrate visualization
    static bool exportHtmlReport(const QString& filePath, const StreamReportData& data, QString* errorMessage = nullptr);

    // Export sample plane matrix (e.g. Prediction / Residual / Reconstruction) to TSV/CSV
    static bool exportBlockMatrixTsv(const QString& filePath, const QString& title, const SamplePlane& plane, QString* errorMessage = nullptr);
};

} // namespace sqa
