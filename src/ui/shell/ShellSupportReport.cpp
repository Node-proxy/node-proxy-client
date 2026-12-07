#include "include/ui/shell/ShellSupportReport.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSysInfo>

#include <algorithm>
#include <array>

#include "NkrVersion.h"
#include "include/global/Brand.hpp"
#include "include/global/Logger.hpp"

namespace ShellSupportReport {
    namespace {
        const QString kHidden = QStringLiteral("[hidden]");
        // Per file, the newest part: a log rotates long before this, so it only trims a runaway one.
        constexpr qint64 kMaxFileBytes = 8 * 1024 * 1024;
        constexpr qint64 kMaxTotalBytes = 32 * 1024 * 1024;

        quint32 crc32(const QByteArray &data) {
            static const auto table = [] {
                std::array<quint32, 256> t{};
                for (quint32 i = 0; i < 256; ++i) {
                    quint32 c = i;
                    for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    t[i] = c;
                }
                return t;
            }();
            quint32 crc = 0xFFFFFFFFu;
            for (const char byte : data) crc = table[(crc ^ static_cast<quint8>(byte)) & 0xFFu] ^ (crc >> 8);
            return crc ^ 0xFFFFFFFFu;
        }

        void put16(QByteArray &out, quint32 value) {
            out.append(static_cast<char>(value & 0xFF));
            out.append(static_cast<char>((value >> 8) & 0xFF));
        }

        void put32(QByteArray &out, quint32 value) {
            put16(out, value & 0xFFFF);
            put16(out, value >> 16);
        }

        // qCompress gives a 4-byte length and a zlib stream; zip wants the raw deflate inside it.
        QByteArray rawDeflate(const QByteArray &data) {
            const QByteArray z = qCompress(data, 9);
            if (z.size() < 10) return {};
            return z.mid(6, z.size() - 10);
        }

        QString redactUrls(const QString &text) {
            static const QRegularExpression http(QStringLiteral(R"((https?://)(?:[^\s/"'<>@]+@)?([^\s/"'<>?#]+)([^\s"'<>]*))"),
                                                 QRegularExpression::CaseInsensitiveOption);
            QString out;
            out.reserve(text.size());
            qsizetype last = 0;
            auto it = http.globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                out += QStringView(text).mid(last, m.capturedStart() - last);
                out += m.captured(1) + m.captured(2);
                const QString rest = m.captured(3);
                if (!rest.isEmpty() && rest != QStringLiteral("/")) out += QStringLiteral("/") + kHidden;
                last = m.capturedEnd();
            }
            out += QStringView(text).mid(last);
            return out;
        }

        QByteArray readTail(const QString &path, qint64 limit) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) return {};
            if (file.size() > limit) file.seek(file.size() - limit);
            return file.readAll();
        }

        QByteArray info() {
            QStringList lines;
            lines << QStringLiteral("%1 %2").arg(Brand::name(), QStringLiteral(NKR_VERSION));
            lines << QStringLiteral("System: %1 (%2, %3)")
                         .arg(QSysInfo::prettyProductName(), QSysInfo::kernelVersion(), QSysInfo::currentCpuArchitecture());
            lines << QStringLiteral("Report time: %1").arg(QDateTime::currentDateTime().toString(Qt::ISODate));
            lines << QStringLiteral("Logs: %1").arg(QDir::toNativeSeparators(Logging::LogDir()));
            return lines.join(QLatin1Char('\n')).toUtf8() + '\n';
        }
    } // namespace

    QString Redact(const QString &text) {
        using RE = QRegularExpression;
        // Share links carry the whole key: keep only the protocol.
        static const RE shareLink(
            QStringLiteral(R"(\b(vless|vmess|trojan|ssr?|hysteria2?|hy2|tuic|anytls|wg|wireguard|awg|naive\+https|naive\+quic|)"
                           R"(shadowtls|mierus?|snell|tt|ssh|socks[45a]*|dnst|slipnet[\w-]*|masterdns|stormdns|throne)://[^\s"'<>]+)"),
            RE::CaseInsensitiveOption);
        static const RE userInfo(QStringLiteral(R"(\b([a-z][a-z0-9+.-]*://)[^\s/@"'<>]+@)"), RE::CaseInsensitiveOption);
        static const RE secretField(
            QStringLiteral(R"((["']?\b(?:password|passwd|pass|uuid|private_?key|pre_?shared_?key|psk|token|auth|auth_?str|secret|)"
                           R"(key|obfs_?password|short_?id|public_?key|username|login)["']?\s*[:=]\s*)("(?:[^"\\]|\\.)*"|'[^']*'|[^\s,;&}\]]+))"),
            RE::CaseInsensitiveOption);
        static const RE uuid(QStringLiteral(R"(\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\b)"), RE::CaseInsensitiveOption);
        static const RE base64Key(QStringLiteral(R"((?<![A-Za-z0-9+/])[A-Za-z0-9+/]{42,43}=)"));
        static const RE longToken(QStringLiteral(R"(\b[A-Za-z0-9_-]{40,}\b)"));
        // The Windows account name in paths.
        static const RE userDir(QStringLiteral(R"(([\\/]Users[\\/])[^\\/\r\n"']+)"), RE::CaseInsensitiveOption);

        QString out = text;
        out.replace(shareLink, QStringLiteral("\\1://") + kHidden);
        out = redactUrls(out);
        out.replace(userInfo, QStringLiteral("\\1") + kHidden + QLatin1Char('@'));
        out.replace(secretField, QStringLiteral("\\1\"") + kHidden + QLatin1Char('"'));
        out.replace(uuid, QStringLiteral("[uuid]"));
        out.replace(base64Key, QStringLiteral("[key]"));
        out.replace(longToken, kHidden);
        out.replace(userDir, QStringLiteral("\\1[user]"));
        return out;
    }

    QByteArray Zip(const QList<QPair<QString, QByteArray>> &entries) {
        const QDateTime now = QDateTime::currentDateTime();
        const quint32 dosTime = (now.time().hour() << 11) | (now.time().minute() << 5) | (now.time().second() / 2);
        const quint32 dosDate = ((qMax(1980, now.date().year()) - 1980) << 9) | (now.date().month() << 5) | now.date().day();

        QByteArray out;
        QByteArray directory;
        for (const auto &[name, data] : entries) {
            const QByteArray fileName = name.toUtf8();
            const quint32 crc = crc32(data);
            QByteArray packed = rawDeflate(data);
            quint32 method = 8;
            if (packed.isEmpty() || packed.size() >= data.size()) {
                packed = data;
                method = 0;
            }
            const quint32 offset = static_cast<quint32>(out.size());

            put32(out, 0x04034b50);
            put16(out, 20);
            put16(out, 0x0800); // UTF-8 names
            put16(out, method);
            put16(out, dosTime);
            put16(out, dosDate);
            put32(out, crc);
            put32(out, static_cast<quint32>(packed.size()));
            put32(out, static_cast<quint32>(data.size()));
            put16(out, static_cast<quint32>(fileName.size()));
            put16(out, 0);
            out += fileName;
            out += packed;

            put32(directory, 0x02014b50);
            put16(directory, 20);
            put16(directory, 20);
            put16(directory, 0x0800);
            put16(directory, method);
            put16(directory, dosTime);
            put16(directory, dosDate);
            put32(directory, crc);
            put32(directory, static_cast<quint32>(packed.size()));
            put32(directory, static_cast<quint32>(data.size()));
            put16(directory, static_cast<quint32>(fileName.size()));
            put16(directory, 0);
            put16(directory, 0);
            put16(directory, 0);
            put16(directory, 0);
            put32(directory, 0);
            put32(directory, offset);
            directory += fileName;
        }
        const quint32 directoryOffset = static_cast<quint32>(out.size());
        out += directory;
        put32(out, 0x06054b50);
        put16(out, 0);
        put16(out, 0);
        put16(out, static_cast<quint32>(entries.size()));
        put16(out, static_cast<quint32>(entries.size()));
        put32(out, static_cast<quint32>(directory.size()));
        put32(out, directoryOffset);
        put16(out, 0);
        return out;
    }

    bool Write(const QString &path, QString *error) {
        Logging::LogFiles(); // flushes the current log
        const QDir dir(Logging::LogDir());
        QFileInfoList files = dir.entryInfoList({QStringLiteral("*.log"), QStringLiteral("*.log.*")}, QDir::Files);
        std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() > b.lastModified(); });

        QList<QPair<QString, QByteArray>> entries;
        entries.append({QStringLiteral("info.txt"), info()});
        qint64 total = 0;
        for (const auto &file : files) {
            if (total >= kMaxTotalBytes) break;
            const QByteArray raw = readTail(file.absoluteFilePath(), qMin(kMaxFileBytes, kMaxTotalBytes - total));
            if (raw.isEmpty()) continue;
            total += raw.size();
            entries.append({QStringLiteral("logs/") + file.fileName(), Redact(QString::fromUtf8(raw)).toUtf8()});
        }

        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(Zip(entries)) < 0 || !out.commit()) {
            if (error != nullptr) *error = out.errorString();
            return false;
        }
        return true;
    }
} // namespace ShellSupportReport
