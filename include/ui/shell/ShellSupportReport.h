#pragma once

#include <QByteArray>
#include <QString>

// The support report: the app's logs in one zip, with passwords, keys, UUIDs and subscription links taken out.
namespace ShellSupportReport {
    // Removes secrets from a log's text: share links, the path and query of URLs, user:password@ parts, UUIDs, keys and
    // the values of secret fields. Server addresses stay, so support can see where a connection went.
    QString Redact(const QString &text);

    // Writes the report to path. error gets the reason on failure.
    bool Write(const QString &path, QString *error);

    // A stored zip of (name, data) entries, deflated where that saves space.
    QByteArray Zip(const QList<QPair<QString, QByteArray>> &entries);
} // namespace ShellSupportReport
