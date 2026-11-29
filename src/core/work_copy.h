#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

namespace bh::core {

// Файлы фонда и их резервные копии. Программа правит сам файл фонда
// (тот, что открыл пользователь), а при открытии и закрытии откладывает
// его копию в «Документы\BiblioHelper\Резервные копии\<имя файла>».
// Раньше программа работала с «рабочими копиями» в папке «Рабочие файлы»:
// функции legacy… помогают перенести правки из них в файл фонда.
class WorkCopies
{
public:
    // XLS и CSV программа не сохраняет: их данные переводятся в новый файл
    // .xlsx рядом с исходным («Фонд.xlsx», при совпадении — «Фонд (2).xlsx»).
    // Если в папку исходника писать нельзя — в «Документы\BiblioHelper\Фонды».
    static bool needsConversion(const QString &file);
    static QString convertedPath(const QString &original);
    // Файл .xlsx, переведённый раньше из этого XLS/CSV (рядом и с тем же именем), или пусто.
    static QString existingConverted(const QString &original);
    static bool convertToXlsx(const QString &original, const QString &target, QString *error = nullptr);

    // Файл занят другой программой (обычно открыт в Excel): сохранить его не получится.
    static bool isLocked(const QString &file);

    // Заменяет target копией source (через временный файл рядом: при ошибке target прежний).
    static bool replaceFile(const QString &target, const QString &source, QString *error = nullptr);

    // Старая рабочая копия этого файла в «Рабочие файлы», изменённая позже
    // самого файла (самая новая из «… (рабочая копия N).xlsx»), или пусто.
    static QString legacyWorkCopy(const QString &original);

    // Старая папка рабочих копий «Документы\BiblioHelper\Рабочие файлы».
    static QString defaultDirectory();
    // «Документы\BiblioHelper\Резервные копии» и «…\Отчёты».
    static QString backupDirectory();
    static QString reportsDirectory();
    // «Документы\BiblioHelper\Экспорт».
    static QString exportDirectory();

    // Резервная копия файла:
    // «Резервные копии\<имя файла>\2026-11-23_10-15-00 при открытии.xlsx».
    // books / withdrawn — сколько в копии действующих и выбывших экземпляров
    // (для окна «Прошлые версии»), -1 — неизвестно.
    // Возвращает путь к копии или пустую строку и текст ошибки.
    // skipIfUnchanged — не делать копию, если файл не изменился с последней копии
    // (тогда возвращается путь к той копии).
    static QString backup(const QString &file, const QString &reason, QString *error = nullptr,
                          int books = -1, int withdrawn = -1, bool skipIfUnchanged = false);

    struct BackupInfo
    {
        QString path;
        QDateTime createdAt;
        QString reason;      // «перед сохранением», «перед очисткой»…
        int books = -1;      // -1 — неизвестно
        int withdrawn = -1;
        qint64 size = 0;
        int sequence = 1;    // «(2)» в имени — вторая копия в ту же секунду
    };
    // Резервные копии файла, новые первыми.
    static QVector<BackupInfo> backups(const QString &workFile);
    // Папка резервных копий файла. У одноимённых файлов из разных папок
    // папки разные: «Фонд», «Фонд (2)»… (путь к файлу записан в «Сведения о копиях.json»).
    static QString backupDirectoryFor(const QString &workFile);
    // Причины автоматических копий.
    static QString openBackupReason();   // «при открытии»
    static QString closeBackupReason();  // «при закрытии»
    static QString saveBackupReason();   // «перед сохранением» (копии прежних версий программы)
    static bool isAutomatic(const QString &reason);
    // Оставляет keep последних автоматических копий (при открытии, при закрытии);
    // копии перед очисткой, восстановлением и т. п. не удаляет. Возвращает число удалённых.
    static int pruneBackups(const QString &workFile, int keep = 30);
};

} // namespace bh::core
