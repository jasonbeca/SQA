#include "i18n_manager.h"
#include <QSettings>

namespace sqa {

I18nManager& I18nManager::instance() {
    static I18nManager s_mgr;
    return s_mgr;
}

I18nManager::I18nManager() {
    initDictionary();
    QSettings s;
    const QString savedLang = s.value("app/language", "en_US").toString();
    m_lang = (savedLang == "zh_CN") ? Language::Chinese : Language::English;
}

void I18nManager::initDictionary() {
    // Menu items
    m_dictZh["&File"] = "文件(&F)";
    m_dictZh["&Open…"] = "打开码流(&O)…";
    m_dictZh["Open &Recent"] = "最近打开(&R)";
    m_dictZh["&Export Report"] = "导出分析报告(&E)";
    m_dictZh["Export Stream Summary &CSV..."] = "导出全流汇总 CSV 报表...";
    m_dictZh["Export Interactive &HTML Report..."] = "导出单文件交互式 HTML 报告...";
    m_dictZh["Export Current Frame &Matrix (TSV)..."] = "导出当前帧样点矩阵 (TSV)...";
    m_dictZh["E&xit"] = "退出(&X)";

    // Modes
    m_dictZh["&Mode"] = "模式(&M)";
    m_dictZh["CodingFlow"] = "编码流分析 (CodingFlow)";
    m_dictZh["Prediction"] = "帧内/帧间预测 (Prediction)";
    m_dictZh["Ref"] = "参考块 (Ref)";
    m_dictZh["Transform"] = "变换与反量化 (Transform)";
    m_dictZh["Reconstruction"] = "滤波前重建样点 (Reconstruction)";
    m_dictZh["Loop Filter"] = "去块滤波 (Deblocking)";
    m_dictZh["SAO Filter"] = "样点自适应补偿 (SAO)";
    m_dictZh["Adaptive Filter"] = "自适应环路滤波 (ALF)";
    m_dictZh["YUV"] = "最终 YUV (YUV)";
    m_dictZh["Info Overlays"] = "丝印叠加 (Info Overlays)";
    m_dictZh["Simple Motion"] = "运动矢量图 (Simple Motion)";

    // Tools & YUVDiff
    m_dictZh["YUVDiff"] = "YUV 差异分析(&Y)";
    m_dictZh["Open debug YUV..."] = "打开外部参考 YUV...";
    m_dictZh["Configure Reference YUV Source..."] = "配置参考 YUV 源向导...";
    m_dictZh["Show Visual Diff Analyzer (Side-by-Side & Heatmap)..."] = "打开视觉差异对比器 (双视口与热力图)...";
    m_dictZh["Close debug YUV"] = "关闭参考 YUV";

    // Dock titles
    m_dictZh["Syntax Info"] = "语法信息 (Syntax Info)";
    m_dictZh["Stream View"] = "码流视图 (Stream View)";
    m_dictZh["Unit Info"] = "编码单元信息 (Unit Info)";
    m_dictZh["DPB Info"] = "参考帧缓存 (DPB Info)";
    m_dictZh["Hex View"] = "十六进制码流 (Hex View)";
    m_dictZh["Selection Info"] = "选区属性 (Selection Info)";

    // Language Menu
    m_dictZh["&Language"] = "语言(&L)";
    m_dictZh["English"] = "English";
    m_dictZh["简体中文"] = "简体中文";
}

void I18nManager::setLanguage(Language lang) {
    if(m_lang != lang) {
        m_lang = lang;
        QSettings s;
        s.setValue("app/language", (lang == Language::Chinese) ? "zh_CN" : "en_US");
        emit languageChanged(lang);
    }
}

QString I18nManager::translate(const QString& /*context*/, const QString& sourceText) const {
    if(m_lang == Language::Chinese) {
        auto it = m_dictZh.find(sourceText);
        if(it != m_dictZh.end()) return it.value();
    }
    return sourceText;
}

} // namespace sqa
