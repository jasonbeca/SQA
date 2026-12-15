#include "report_exporter.h"
#include <QFile>
#include <QTextStream>
#include <QFileInfo>
#include <algorithm>
#include <numeric>
#include <cmath>

namespace sqa {

bool ReportExporter::exportCsvReport(const QString& filePath, const StreamReportData& data, QString* errorMessage) {
    QFile file(filePath);
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if(errorMessage) *errorMessage = file.errorString();
        return false;
    }

    QTextStream out(&file);
    // Write UTF-8 BOM so Excel opens with correct encoding
    out.setGenerateByteOrderMark(true);

    // Section 1: Stream metadata
    out << "# SQA — SVAC3 Bitstream Analysis Report\n";
    out << "# Stream File: " << QFileInfo(data.streamPath).fileName() << "\n";
    out << "# Full Path: " << data.streamPath << "\n";
    out << "# Resolution: " << data.width << " x " << data.height << "\n";
    out << "# Bit Depth: " << data.bitDepth << "-bit\n";
    out << "# Profile: 0x" << QString::number(data.profileId, 16).toUpper() << "\n";
    out << "# LCU Size: " << data.lcuSize << " x " << data.lcuSize << "\n";
    out << "# Total Pictures: " << data.frames.size() << "\n\n";

    // Summary calculation
    std::size_t iCount = 0, pCount = 0, bCount = 0;
    std::int64_t totalBytes = 0;
    double sumQp = 0.0;
    double sumPsnrY = 0.0, sumSsimY = 0.0;
    std::size_t metricCount = 0;

    for(const auto& f : data.frames) {
        if(f.codingType == 1) ++iCount;
        else if(f.codingType == 2) ++pCount;
        else ++bCount;
        totalBytes += f.fileBytes;
        sumQp += f.qp;
        if(f.metricValid) {
            sumPsnrY += f.psnrY;
            sumSsimY += f.ssimY;
            ++metricCount;
        }
    }

    const double avgQp = data.frames.empty() ? 0.0 : (sumQp / double(data.frames.size()));
    const double avgPsnrY = metricCount > 0 ? (sumPsnrY / double(metricCount)) : 0.0;
    const double avgSsimY = metricCount > 0 ? (sumSsimY / double(metricCount)) : 0.0;

    out << "# Summary Statistics\n";
    out << "Metric,Value\n";
    out << "Total Pictures," << data.frames.size() << "\n";
    out << "I Pictures," << iCount << "\n";
    out << "P Pictures," << pCount << "\n";
    out << "B Pictures," << bCount << "\n";
    out << "Average QP," << QString::number(avgQp, 'f', 2) << "\n";
    out << "Total Stream Size (Bytes)," << totalBytes << "\n";
    if(metricCount > 0) {
        out << "Average PSNR Y (dB)," << QString::number(avgPsnrY, 'f', 3) << "\n";
        out << "Average SSIM Y," << QString::number(avgSsimY, 'f', 4) << "\n";
    }
    out << "\n";

    // Section 2: Detailed Frame Breakdown
    out << "Decode Order,Display Order,POC,Type,Bytes,Bits,QP,Ref L0,PSNR Y (dB),PSNR U (dB),PSNR V (dB),SSIM Y,SSIM U,SSIM V,Status\n";

    for(std::size_t i = 0; i < data.frames.size(); ++i) {
        const auto& f = data.frames[i];
        out << i << ",";
        out << f.displayIndex << ",";
        out << (f.pocKnown ? QString::number(f.poc) : "N/A") << ",";
        out << f.typeString() << ",";
        out << f.fileBytes << ",";
        out << (f.fileBytes * 8) << ",";
        out << f.qp << ",";

        // References
        QString refStr;
        for(std::size_t r = 0; r < f.references.size(); ++r) {
            if(r > 0) refStr += ";";
            refStr += QString::number(f.references[r]);
        }
        out << "\"" << refStr << "\",";

        // Metrics
        if(f.metricValid) {
            out << QString::number(f.psnrY, 'f', 2) << ",";
            out << QString::number(f.psnrU, 'f', 2) << ",";
            out << QString::number(f.psnrV, 'f', 2) << ",";
            out << QString::number(f.ssimY, 'f', 4) << ",";
            out << QString::number(f.ssimU, 'f', 4) << ",";
            out << QString::number(f.ssimV, 'f', 4) << ",";
        } else {
            out << "N/A,N/A,N/A,N/A,N/A,N/A,";
        }

        // Status
        QString status = "Decoded";
        if(data.decodedPictures && i < data.decodedPictures->size()) {
            const auto& view = (*data.decodedPictures)[i];
            if(!view.state.isEmpty()) status = view.state;
            else if(!view.error.isEmpty()) status = view.error;
        }
        out << "\"" << status << "\"\n";
    }

    return true;
}

bool ReportExporter::exportHtmlReport(const QString& filePath, const StreamReportData& data, QString* errorMessage) {
    QFile file(filePath);
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if(errorMessage) *errorMessage = file.errorString();
        return false;
    }

    QTextStream out(&file);

    // Summary calculation
    std::size_t iCount = 0, pCount = 0, bCount = 0;
    std::int64_t totalBytes = 0;
    std::int64_t maxFrameBits = 1;
    double sumQp = 0.0;
    double sumPsnrY = 0.0, sumSsimY = 0.0;
    std::size_t metricCount = 0;

    for(const auto& f : data.frames) {
        if(f.codingType == 1) ++iCount;
        else if(f.codingType == 2) ++pCount;
        else ++bCount;
        totalBytes += f.fileBytes;
        maxFrameBits = std::max(maxFrameBits, f.fileBytes * 8);
        sumQp += f.qp;
        if(f.metricValid) {
            sumPsnrY += f.psnrY;
            sumSsimY += f.ssimY;
            ++metricCount;
        }
    }

    const double avgQp = data.frames.empty() ? 0.0 : (sumQp / double(data.frames.size()));
    const double avgPsnrY = metricCount > 0 ? (sumPsnrY / double(metricCount)) : 0.0;
    const double avgSsimY = metricCount > 0 ? (sumSsimY / double(metricCount)) : 0.0;
    const QString fileName = QFileInfo(data.streamPath).fileName();

    out << "<!DOCTYPE html>\n";
    out << "<html lang=\"en\">\n";
    out << "<head>\n";
    out << "  <meta charset=\"UTF-8\">\n";
    out << "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">\n";
    out << "  <title>SQA Report - " << fileName << "</title>\n";
    out << "  <style>\n";
    out << "    :root {\n";
    out << "      --bg-color: #f7f9fa; --card-bg: #ffffff; --text-primary: #1f2329;\n";
    out << "      --text-secondary: #646a73; --border: #dee0e3; --i-color: #d9383a;\n";
    out << "      --p-color: #1f74db; --b-color: #2ea44f;\n";
    out << "    }\n";
    out << "    body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif;\n";
    out << "           background: var(--bg-color); color: var(--text-primary); margin: 0; padding: 24px; }\n";
    out << "    .container { max-width: 1200px; margin: 0 auto; }\n";
    out << "    .header { margin-bottom: 24px; display: flex; justify-content: space-between; align-items: flex-end; }\n";
    out << "    .title { font-size: 24px; font-weight: 700; margin: 0; color: #1370d9; }\n";
    out << "    .subtitle { font-size: 13px; color: var(--text-secondary); margin-top: 4px; }\n";
    out << "    .cards { display: grid; grid-template-columns: repeat(auto-fit, minmax(200px, 1fr)); gap: 16px; margin-bottom: 24px; }\n";
    out << "    .card { background: var(--card-bg); border: 1px solid var(--border); border-radius: 8px; padding: 16px; box-shadow: 0 1px 3px rgba(0,0,0,0.04); }\n";
    out << "    .card-title { font-size: 12px; font-weight: 600; color: var(--text-secondary); text-transform: uppercase; margin-bottom: 8px; }\n";
    out << "    .card-value { font-size: 24px; font-weight: 700; }\n";
    out << "    .chart-card { background: var(--card-bg); border: 1px solid var(--border); border-radius: 8px; padding: 20px; margin-bottom: 24px; }\n";
    out << "    .chart-title { font-size: 15px; font-weight: 600; margin-bottom: 12px; display: flex; justify-content: space-between; align-items: center; }\n";
    out << "    .legend { display: flex; gap: 16px; font-size: 12px; font-weight: 500; }\n";
    out << "    .legend-item { display: flex; align-items: center; gap: 6px; }\n";
    out << "    .legend-color { width: 12px; height: 12px; border-radius: 2px; }\n";
    out << "    .table-container { background: var(--card-bg); border: 1px solid var(--border); border-radius: 8px; overflow: hidden; }\n";
    out << "    table { width: 100%; border-collapse: collapse; font-size: 12px; text-align: left; }\n";
    out << "    th { background: #eff0f1; font-weight: 600; padding: 10px 12px; border-bottom: 1px solid var(--border); position: sticky; top: 0; }\n";
    out << "    td { padding: 8px 12px; border-bottom: 1px solid #f0f1f2; }\n";
    out << "    tr:hover { background-color: #f2f7ff; }\n";
    out << "    .badge { display: inline-block; padding: 2px 6px; border-radius: 3px; font-weight: 700; font-size: 11px; color: #fff; }\n";
    out << "    .badge-I { background-color: var(--i-color); }\n";
    out << "    .badge-P { background-color: var(--p-color); }\n";
    out << "    .badge-B { background-color: var(--b-color); }\n";
    out << "  </style>\n";
    out << "</head>\n";
    out << "<body>\n";
    out << "<div class=\"container\">\n";
    out << "  <div class=\"header\">\n";
    out << "    <div>\n";
    out << "      <h1 class=\"title\">SQA Stream Analysis Report</h1>\n";
    out << "      <div class=\"subtitle\">" << fileName << " &bull; " << data.width << "x" << data.height << " &bull; " << data.bitDepth << "-bit SVAC3</div>\n";
    out << "    </div>\n";
    out << "    <div class=\"subtitle\">Generated by SQA Bitstream Analyzer</div>\n";
    out << "  </div>\n";

    // Summary Metric Cards
    out << "  <div class=\"cards\">\n";
    out << "    <div class=\"card\"><div class=\"card-title\">Total Frames</div><div class=\"card-value\">" << data.frames.size() << "</div></div>\n";
    out << "    <div class=\"card\"><div class=\"card-title\">I / P / B Ratio</div><div class=\"card-value\">" << iCount << " / " << pCount << " / " << bCount << "</div></div>\n";
    out << "    <div class=\"card\"><div class=\"card-title\">Average QP</div><div class=\"card-value\">" << QString::number(avgQp, 'f', 2) << "</div></div>\n";
    out << "    <div class=\"card\"><div class=\"card-title\">Total Size</div><div class=\"card-value\">" << QString::number(double(totalBytes) / (1024.0 * 1024.0), 'f', 2) << " MB</div></div>\n";
    if(metricCount > 0) {
        out << "    <div class=\"card\"><div class=\"card-title\">Avg PSNR Y</div><div class=\"card-value\">" << QString::number(avgPsnrY, 'f', 2) << " dB</div></div>\n";
        out << "    <div class=\"card\"><div class=\"card-title\">Avg SSIM Y</div><div class=\"card-value\">" << QString::number(avgSsimY, 'f', 4) << "</div></div>\n";
    }
    out << "  </div>\n";

    // Bitrate SVG Chart
    const int svgW = 1140;
    const int svgH = 160;
    const int barCount = int(data.frames.size());
    const double barWidth = barCount > 0 ? (double(svgW) / double(barCount)) : 1.0;

    out << "  <div class=\"chart-card\">\n";
    out << "    <div class=\"chart-title\">\n";
    out << "      <span>Bitrate Distribution (Bits per Frame)</span>\n";
    out << "      <div class=\"legend\">\n";
    out << "        <div class=\"legend-item\"><div class=\"legend-color\" style=\"background: var(--i-color);\"></div> I-Frame</div>\n";
    out << "        <div class=\"legend-item\"><div class=\"legend-color\" style=\"background: var(--p-color);\"></div> P-Frame</div>\n";
    out << "        <div class=\"legend-item\"><div class=\"legend-color\" style=\"background: var(--b-color);\"></div> B-Frame</div>\n";
    out << "      </div>\n";
    out << "    </div>\n";
    out << "    <svg width=\"100%\" height=\"" << svgH << "\" viewBox=\"0 0 " << svgW << " " << svgH << "\" preserveAspectRatio=\"none\" style=\"display: block;\">\n";

    for(std::size_t i = 0; i < data.frames.size(); ++i) {
        const auto& f = data.frames[i];
        const double hRatio = double(f.fileBytes * 8) / double(maxFrameBits);
        const double bh = std::max(2.0, hRatio * (svgH - 10));
        const double bx = double(i) * barWidth;
        const double by = svgH - bh;
        const QString color = (f.codingType == 1) ? "var(--i-color)" : ((f.codingType == 2) ? "var(--p-color)" : "var(--b-color)");
        out << "      <rect x=\"" << QString::number(bx, 'f', 1) << "\" y=\"" << QString::number(by, 'f', 1)
            << "\" width=\"" << QString::number(std::max(1.0, barWidth - 1.0), 'f', 1)
            << "\" height=\"" << QString::number(bh, 'f', 1)
            << "\" fill=\"" << color << "\">\n";
        out << "        <title>Frame " << i << " (" << f.typeString() << "): " << (f.fileBytes * 8) << " bits, QP " << f.qp << "</title>\n";
        out << "      </rect>\n";
    }
    out << "    </svg>\n";
    out << "  </div>\n";

    // Frame Table
    out << "  <div class=\"table-container\">\n";
    out << "    <table>\n";
    out << "      <thead>\n";
    out << "        <tr>\n";
    out << "          <th>Decode</th><th>Display</th><th>POC</th><th>Type</th><th>Bytes</th><th>Bits</th><th>QP</th><th>Ref L0</th><th>PSNR Y</th><th>SSIM Y</th><th>Status</th>\n";
    out << "        </tr>\n";
    out << "      </thead>\n";
    out << "      <tbody>\n";

    for(std::size_t i = 0; i < data.frames.size(); ++i) {
        const auto& f = data.frames[i];
        const QString typeStr = f.typeString();
        out << "        <tr>\n";
        out << "          <td>" << i << "</td>\n";
        out << "          <td>" << f.displayIndex << "</td>\n";
        out << "          <td>" << (f.pocKnown ? QString::number(f.poc) : "N/A") << "</td>\n";
        out << "          <td><span class=\"badge badge-" << typeStr << "\">" << typeStr << "</span></td>\n";
        out << "          <td>" << f.fileBytes << "</td>\n";
        out << "          <td>" << (f.fileBytes * 8) << "</td>\n";
        out << "          <td>" << f.qp << "</td>\n";

        QString refStr;
        for(std::size_t r = 0; r < f.references.size(); ++r) {
            if(r > 0) refStr += ", ";
            refStr += QString::number(f.references[r]);
        }
        out << "          <td>" << (refStr.isEmpty() ? "-" : refStr) << "</td>\n";

        if(f.metricValid) {
            out << "          <td>" << QString::number(f.psnrY, 'f', 2) << "</td>\n";
            out << "          <td>" << QString::number(f.ssimY, 'f', 4) << "</td>\n";
        } else {
            out << "          <td>-</td><td>-</td>\n";
        }

        QString status = "Decoded";
        if(data.decodedPictures && i < data.decodedPictures->size()) {
            const auto& view = (*data.decodedPictures)[i];
            if(!view.state.isEmpty()) status = view.state;
            else if(!view.error.isEmpty()) status = view.error;
        }
        out << "          <td>" << status << "</td>\n";
        out << "        </tr>\n";
    }

    out << "      </tbody>\n";
    out << "    </table>\n";
    out << "  </div>\n";
    out << "</div>\n";
    out << "</body>\n";
    out << "</html>\n";

    return true;
}

bool ReportExporter::exportBlockMatrixTsv(const QString& filePath, const QString& title, const SamplePlane& plane, QString* errorMessage) {
    QFile file(filePath);
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if(errorMessage) *errorMessage = file.errorString();
        return false;
    }

    QTextStream out(&file);
    out << "# " << title << "\n";
    out << "# Dimensions: " << plane.width() << " x " << plane.height() << "\n";
    out << "# Bit Depth: " << plane.bitDepth() << "-bit\n";

    for(unsigned y = 0; y < plane.height(); ++y) {
        for(unsigned x = 0; x < plane.width(); ++x) {
            if(x > 0) out << "\t";
            auto val = plane.sample(int(x), int(y));
            if(val) out << *val;
            else out << "0";
        }
        out << "\n";
    }

    return true;
}

} // namespace sqa
