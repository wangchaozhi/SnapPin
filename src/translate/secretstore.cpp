#include "secretstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSettings>
#include <QStandardPaths>

namespace {

QString secretsFilePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return QDir(dir).filePath(QStringLiteral("secrets.ini"));
}

void restrictPermissions(const QString& path)
{
#ifndef Q_OS_WIN
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#else
    Q_UNUSED(path)
#endif
}

} // namespace

QString readSecret(const QString& key)
{
    const QString path = secretsFilePath();
    if (!QFile::exists(path))
        return QString();
    const QSettings s(path, QSettings::IniFormat);
    return s.value(key).toString();
}

bool writeSecret(const QString& key, const QString& value)
{
    const QString path = secretsFilePath();
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir))
        return false;
    QSettings s(path, QSettings::IniFormat);
    if (value.isEmpty())
        s.remove(key);
    else
        s.setValue(key, value);
    s.sync();
    restrictPermissions(path);
    return s.status() == QSettings::NoError;
}

QString secretStoreName()
{
    return QObject::tr("本地配置文件（仅当前用户可读）");
}
