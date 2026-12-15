#pragma once

#include <QObject>
#include <QString>
#include <QMap>
#include <QTranslator>
#include <QApplication>

namespace sqa {

enum class Language {
    English,
    Chinese
};

class I18nManager : public QObject {
    Q_OBJECT
public:
    static I18nManager& instance();

    Language currentLanguage() const { return m_lang; }
    void setLanguage(Language lang);

    // Dynamic translation lookup helper
    QString translate(const QString& context, const QString& sourceText) const;

signals:
    void languageChanged(Language lang);

private:
    I18nManager();
    void initDictionary();

    Language m_lang{Language::English};
    QMap<QString, QString> m_dictZh;
};

// Convenience global translator function
inline QString trText(const QString& text) {
    return I18nManager::instance().translate("SQA", text);
}

} // namespace sqa
