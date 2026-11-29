#include "work_copy.h"

#include "app_settings.h"

#include "csv_import.h"
#include "xls_import.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>

namespace bh::core {

namespace {

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

} // namespace

QString WorkCopies::defaultDirectory()
{
    return QDir(AppSettings::dataRoot()).filePath(QStringLiteral("Рабочие файлы"));
}

QString WorkCopies::backupDirectory()
{
    return QDir::cleanPath(QDir(defaultDirectory()).filePath(QStringLiteral("../Резервные копии")));
}

QString WorkCopies::exportDirectory()
{
    return QDir::cleanPath(QDir(defaultDirectory()).filePath(QStringLiteral("../Экспорт")));
}

QString WorkCopies::reportsDirectory()
{
    return QDir::cleanPath(QDir(defaultDirectory()).filePath(QStringLiteral("../Отчёты")));
}

namespace {

const char kBackupIndex[] = "Сведения о копиях.json";
const char kBackupStamp[] = "yyyy-MM-dd_HH-mm-ss";
// Какой файл копируется в эту папку (у одноимённых файлов папки разные).
const char kSourceKey[] = "_файл";

QJsonObject readIndex(const QDir &dir)
{
    QFile file(dir.filePath(QString::fromUtf8(kBackupIndex)));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool sameContent(const QString &a, const QString &b)
{
    QFile fa(a);
    QFile fb(b);
    if (fa.size() != fb.size() || !fa.open(QIODevice::ReadOnly) || !fb.open(QIODevice::ReadOnly))
        return false;
    while (!fa.atEnd()) {
        if (fa.read(1 << 20) != fb.read(1 << 20))
            return false;
    }
    return true;
}

void writeIndex(const QDir &dir, const QJsonObject &index)
{
    QSaveFile file(dir.filePath(QString::fromUtf8(kBackupIndex)));
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(index).toJson(QJsonDocument::Indented));
        file.commit();
    }
}

} // namespace

QString WorkCopies::backupDirectoryFor(const QString &workFile)
{
    const QString source = QDir::cleanPath(QFileInfo(workFile).absoluteFilePath());
    const QString base = QFileInfo(workFile).completeBaseName();
    for (int n = 1;; ++n) {
        const QDir dir(QDir(backupDirectory()).filePath(n == 1 ? base : QStringLiteral("%1 (%2)").arg(base).arg(n)));
        if (!dir.exists())
            return dir.path();
        const QString owner = readIndex(dir).value(QLatin1String(kSourceKey)).toString();
        // Папка без записи о файле — от прежних версий программы или пустая: берём её.
        if (owner.isEmpty() || owner.compare(source, Qt::CaseInsensitive) == 0)
            return dir.path();
    }
}

QString WorkCopies::openBackupReason()
{
    return QStringLiteral("при открытии");
}

QString WorkCopies::closeBackupReason()
{
    return QStringLiteral("при закрытии");
}

QString WorkCopies::saveBackupReason()
{
    return QStringLiteral("перед сохранением");
}

bool WorkCopies::isAutomatic(const QString &reason)
{
    return reason == openBackupReason() || reason == closeBackupReason() || reason == saveBackupReason();
}

QString WorkCopies::backup(const QString &file, const QString &reason, QString *error, int books, int withdrawn,
                           bool skipIfUnchanged)
{
    const QFileInfo source(file);
    if (!source.isFile()) {
        setError(error, QStringLiteral("Файл не найден: %1").arg(QDir::toNativeSeparators(file)));
        return {};
    }
    const QDir dir(backupDirectoryFor(file));
    if (!QDir().mkpath(dir.path())) {
        setError(error, QStringLiteral("Не удалось создать папку резервных копий: %1")
                            .arg(QDir::toNativeSeparators(dir.path())));
        return {};
    }
    if (skipIfUnchanged) {
        const QVector<BackupInfo> existing = backups(file);
        if (!existing.isEmpty() && sameContent(existing.first().path, file))
            return existing.first().path;
    }
    const QString stamp = QDateTime::currentDateTime().toString(QString::fromLatin1(kBackupStamp));
    QString target;
    for (int n = 1;; ++n) {
        const QString name = n == 1 ? QStringLiteral("%1 %2.%3").arg(stamp, reason, source.suffix())
                                    : QStringLiteral("%1 %2 (%3).%4").arg(stamp, reason).arg(n).arg(source.suffix());
        target = dir.filePath(name);
        if (!QFileInfo::exists(target))
            break;
    }
    if (!QFile::copy(file, target)) {
        setError(error, QStringLiteral("Не удалось сделать резервную копию в %1").arg(QDir::toNativeSeparators(dir.path())));
        return {};
    }
    // Копия файла «только для чтения» тоже была бы такой — её потом не удалить при чистке.
    QFile::setPermissions(target, QFile::permissions(target) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
    QJsonObject index = readIndex(dir);
    index.insert(QLatin1String(kSourceKey), QDir::cleanPath(source.absoluteFilePath()));
    if (books >= 0) {
        QJsonObject info;
        info.insert(QStringLiteral("books"), books);
        info.insert(QStringLiteral("withdrawn"), withdrawn);
        index.insert(QFileInfo(target).fileName(), info);
    }
    writeIndex(dir, index);
    return target;
}

QVector<WorkCopies::BackupInfo> WorkCopies::backups(const QString &workFile)
{
    QVector<BackupInfo> result;
    const QDir dir(backupDirectoryFor(workFile));
    if (!dir.exists())
        return result;
    const QJsonObject index = readIndex(dir);
    static const QRegularExpression name(QStringLiteral("^(\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}(?:-\\d{2})?) (.+?)(?: \\((\\d+)\\))?$"));
    for (const QFileInfo &file : dir.entryInfoList({QStringLiteral("*.xlsx")}, QDir::Files)) {
        BackupInfo info;
        info.path = file.absoluteFilePath();
        info.size = file.size();
        const auto match = name.match(file.completeBaseName());
        if (match.hasMatch()) {
            const QString stamp = match.captured(1);
            info.createdAt = QDateTime::fromString(stamp, stamp.size() > 16 ? QString::fromLatin1(kBackupStamp)
                                                                             : QStringLiteral("yyyy-MM-dd_HH-mm"));
            info.reason = match.captured(2);
            if (!match.captured(3).isEmpty())
                info.sequence = match.captured(3).toInt();
        }
        if (!info.createdAt.isValid())
            info.createdAt = file.lastModified();
        const QJsonObject meta = index.value(file.fileName()).toObject();
        info.books = meta.value(QStringLiteral("books")).toInt(-1);
        info.withdrawn = meta.value(QStringLiteral("withdrawn")).toInt(-1);
        result.push_back(info);
    }
    std::sort(result.begin(), result.end(), [](const BackupInfo &a, const BackupInfo &b) {
        return a.createdAt != b.createdAt ? a.createdAt > b.createdAt : a.sequence > b.sequence;
    });
    return result;
}

int WorkCopies::pruneBackups(const QString &workFile, int keep)
{
    const QDir dir(backupDirectoryFor(workFile));
    QJsonObject index = readIndex(dir);
    int kept = 0;
    int removed = 0;
    for (const BackupInfo &info : backups(workFile)) {
        if (!isAutomatic(info.reason))
            continue;
        if (++kept <= keep)
            continue;
        if (QFile::remove(info.path)) {
            index.remove(QFileInfo(info.path).fileName());
            ++removed;
        }
    }
    if (removed > 0)
        writeIndex(dir, index);
    return removed;
}

bool WorkCopies::needsConversion(const QString &file)
{
    const QString suffix = QFileInfo(file).suffix().toLower();
    return suffix == QLatin1String("xls") || suffix == QLatin1String("csv") || suffix == QLatin1String("txt");
}

namespace {

QString writableFolderFor(const QString &original)
{
    const QString dir = QFileInfo(original).absolutePath();
    // Пробуем создать файл: QFileInfo::isWritable на Windows о правах папки не знает.
    QFile probe(QDir(dir).filePath(QStringLiteral(".bh-write-test")));
    if (probe.open(QIODevice::WriteOnly)) {
        probe.close();
        probe.remove();
        return dir;
    }
    const QString fallback = QDir(AppSettings::dataRoot()).filePath(QStringLiteral("Фонды"));
    QDir().mkpath(fallback);
    return fallback;
}

} // namespace

QString WorkCopies::existingConverted(const QString &original)
{
    const QFileInfo source(original);
    for (const QString &dir : {source.absolutePath(), QDir(AppSettings::dataRoot()).filePath(QStringLiteral("Фонды"))}) {
        const QString candidate = QDir(dir).filePath(source.completeBaseName() + QStringLiteral(".xlsx"));
        if (QFileInfo(candidate).isFile())
            return candidate;
    }
    return {};
}

QString WorkCopies::convertedPath(const QString &original)
{
    const QFileInfo source(original);
    const QDir dir(writableFolderFor(original));
    for (int n = 1;; ++n) {
        const QString name = n == 1 ? QStringLiteral("%1.xlsx").arg(source.completeBaseName())
                                    : QStringLiteral("%1 (%2).xlsx").arg(source.completeBaseName()).arg(n);
        if (!QFileInfo::exists(dir.filePath(name)))
            return dir.filePath(name);
    }
}

bool WorkCopies::convertToXlsx(const QString &original, const QString &target, QString *error)
{
    if (!QFileInfo(original).isFile()) {
        setError(error, QStringLiteral("Файл не найден: %1").arg(QDir::toNativeSeparators(original)));
        return false;
    }
    const bool xls = QFileInfo(original).suffix().compare(QLatin1String("xls"), Qt::CaseInsensitive) == 0;
    bool ok = false;
    if (xls) {
        QVector<XlsImport::Sheet> sheets;
        ok = XlsImport::read(original, &sheets, error) && XlsImport::writeXlsx(sheets, target, error);
    } else {
        CsvImport::Table table;
        ok = CsvImport::read(original, &table, error) && CsvImport::writeXlsx(table, target, error);
    }
    if (!ok)
        QFile::remove(target);
    return ok;
}

bool WorkCopies::isLocked(const QString &file)
{
    const QFileInfo info(file);
    if (!info.isFile())
        return false;
    // Excel кладёт рядом служебный файл «~$Имя.xlsx» (у длинных имён без первых двух букв).
    const QDir dir = info.absoluteDir();
    for (const QString &owner : {QStringLiteral("~$") + info.fileName(), QStringLiteral("~$") + info.fileName().mid(2)}) {
        if (QFileInfo(dir.filePath(owner)).isFile())
            return true;
    }
    // Открытый в Excel файл Windows не даёт открыть на запись. Append ничего не меняет в файле.
    QFile probe(file);
    if (!probe.open(QIODevice::Append))
        return true;
    probe.close();
    return false;
}

bool WorkCopies::replaceFile(const QString &target, const QString &source, QString *error)
{
    const QString staged = target + QStringLiteral(".bh-new");
    QFile::remove(staged);
    if (!QFile::copy(source, staged)) {
        setError(error, QStringLiteral("Не удалось скопировать %1").arg(QDir::toNativeSeparators(source)));
        return false;
    }
    const auto writable = QFileDevice::WriteOwner | QFileDevice::WriteUser;
    QFile::setPermissions(staged, QFile::permissions(staged) | writable);
    QFile::setPermissions(target, QFile::permissions(target) | writable);
    if (!QFile::remove(target) || !QFile::rename(staged, target)) {
        QFile::remove(staged);
        setError(error, QStringLiteral("Не удалось заменить файл %1").arg(QDir::toNativeSeparators(target)));
        return false;
    }
    return true;
}

QString WorkCopies::legacyWorkCopy(const QString &original)
{
    const QFileInfo source(original);
    const QDir dir(defaultDirectory());
    if (!dir.exists() || QDir::cleanPath(source.absolutePath()).compare(QDir::cleanPath(dir.absolutePath()),
                                                                        Qt::CaseInsensitive) == 0)
        return {};
    const QString base = QRegularExpression::escape(source.completeBaseName());
    const QRegularExpression name(QStringLiteral("^%1 \\(рабочая копия(?: \\d+)?\\)\\.xlsx$").arg(base),
                                  QRegularExpression::CaseInsensitiveOption);
    QFileInfo newest;
    for (const QFileInfo &file : dir.entryInfoList({QStringLiteral("*.xlsx")}, QDir::Files)) {
        if (name.match(file.fileName()).hasMatch() && (!newest.exists() || file.lastModified() > newest.lastModified()))
            newest = file;
    }
    if (!newest.exists() || newest.lastModified() <= source.lastModified())
        return {};
    return newest.absoluteFilePath();
}

} // namespace bh::core
