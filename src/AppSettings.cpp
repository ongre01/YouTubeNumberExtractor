#include "AppSettings.h"

#include <QByteArray>
#include <QSettings>
#include <QtGlobal>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

namespace
{
constexpr auto UrlsKey = "input/youtubeUrls";
constexpr auto PagesKey = "input/commentPages";
constexpr auto EncryptedApiKey = "security/apiKeyDpapi";

#ifdef Q_OS_WIN
bool protectKey(const QString &key, QByteArray &protectedBytes, QString &error)
{
    QByteArray plain = key.toUtf8();
    DATA_BLOB input{static_cast<DWORD>(plain.size()),
                    reinterpret_cast<BYTE *>(plain.data())};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"YouTubeNumberExtractor API Key", nullptr,
                          nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
    {
        error = QStringLiteral("Windows DPAPI 암호화 실패 (오류 코드 %1)")
                    .arg(static_cast<qulonglong>(GetLastError()));
        plain.fill('\0');
        return false;
    }
    protectedBytes = QByteArray(reinterpret_cast<const char *>(output.pbData),
                                static_cast<qsizetype>(output.cbData));
    LocalFree(output.pbData);
    plain.fill('\0');
    return true;
}

bool unprotectKey(const QByteArray &protectedBytes, QString &key, QString &error)
{
    // WinCrypt accepts a mutable DATA_BLOB even though it does not modify its data.
    QByteArray copy = protectedBytes;
    DATA_BLOB input{static_cast<DWORD>(copy.size()),
                    reinterpret_cast<BYTE *>(copy.data())};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output))
    {
        error = QStringLiteral("저장된 API 키 복호화 실패 (다른 Windows 사용자/PC이거나 데이터 손상, 오류 코드 %1)")
                    .arg(static_cast<qulonglong>(GetLastError()));
        return false;
    }
    QByteArray plain(reinterpret_cast<const char *>(output.pbData),
                     static_cast<qsizetype>(output.cbData));
    key = QString::fromUtf8(plain);
    plain.fill('\0');
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return true;
}
#endif
}

AppSettingsData AppSettings::load(QSettings &settings, QString *warning)
{
    if (warning)
        warning->clear();

    AppSettingsData result;
    result.youtubeUrls = settings.value(QString::fromLatin1(UrlsKey)).toString();
    result.commentPages = qBound(1, settings.value(QString::fromLatin1(PagesKey), 3).toInt(), 20);

    const QString encoded = settings.value(QString::fromLatin1(EncryptedApiKey)).toString();
    if (encoded.isEmpty())
        return result;

#ifdef Q_OS_WIN
    const QByteArray ciphertext = QByteArray::fromBase64(encoded.toLatin1());
    QString error;
    if (ciphertext.isEmpty() || !unprotectKey(ciphertext, result.apiKey, error))
    {
        if (warning)
            *warning = ciphertext.isEmpty()
                ? QStringLiteral("저장된 API 키 형식이 잘못되었습니다. 다시 입력해 주세요.")
                : error;
    }
#else
    if (warning)
        *warning = QStringLiteral("저장된 API 키는 Windows DPAPI로 보호되어 이 운영체제에서는 복원할 수 없습니다.");
#endif
    return result;
}

bool AppSettings::save(QSettings &settings, const AppSettingsData &data, QString *error)
{
    if (error)
        error->clear();

    settings.setValue(QString::fromLatin1(UrlsKey), data.youtubeUrls);
    settings.setValue(QString::fromLatin1(PagesKey), qBound(1, data.commentPages, 20));

    bool keySaved = true;
    QString keyError;
    if (data.apiKey.trimmed().isEmpty())
    {
        settings.remove(QString::fromLatin1(EncryptedApiKey));
    }
    else
    {
#ifdef Q_OS_WIN
        QByteArray ciphertext;
        if (protectKey(data.apiKey.trimmed(), ciphertext, keyError))
        {
            settings.setValue(QString::fromLatin1(EncryptedApiKey),
                              QString::fromLatin1(ciphertext.toBase64()));
        }
        else
        {
            // Do not silently restore an old, now-stale key on the next start.
            settings.remove(QString::fromLatin1(EncryptedApiKey));
            keySaved = false;
        }
#else
        settings.remove(QString::fromLatin1(EncryptedApiKey));
        keySaved = false;
        keyError = QStringLiteral("Windows 이외 환경에서는 API 키를 안전하게 저장할 수 없어 키 저장을 건너뛰었습니다.");
#endif
    }

    settings.sync();
    if (settings.status() != QSettings::NoError)
    {
        if (error)
            *error = QStringLiteral("INI 설정 파일 저장 실패: %1").arg(settings.fileName());
        return false;
    }
    if (!keySaved && error)
        *error = QStringLiteral("URL은 저장했지만 API 키는 저장하지 못했습니다. %1").arg(keyError);
    return keySaved;
}
