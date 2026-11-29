// Этап 4: внутренние ID экземпляров, правка и добавление записей, отмена,
// запись изменений в рабочую копию.

#include "core/book_groups.h"
#include "core/copy_ids.h"
#include "core/fund_sheet.h"
#include "core/withdrawal_archive.h"
#include "core/withdrawal_report.h"
#include "io/xlsx_workbook.h"
#include "models/fund_filter_proxy.h"
#include "models/fund_table_model.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using bh::core::ColumnRole;
using bh::core::CopyIds;
using bh::core::FundSheet;
using bh::core::FundSheetReader;
using bh::io::XlsxWorkbook;

class EditingTest : public QObject
{
    Q_OBJECT

private slots:
    void valueFromInput();
    void idsSurviveReopen();
    void idsFollowShiftedRows();
    void editAddUndo();
    void writeAndReopen();
    void withdrawUndoRestore();
    void withdrawWriteAndReopen();
    void report();
    void archive();
    void bookGroups();
    void nextInventoryNumber();
    void addCopies();
    void noteFields();
    void noteFieldBeforePendingStatus();

private:
    static QString dataPath(const QString &name)
    {
        return QDir(QStringLiteral(BH_TEST_DATA_DIR)).filePath(name);
    }

    static bool openSheet(XlsxWorkbook &wb, const QString &path, FundSheet *sheet)
    {
        QString error;
        if (!wb.open(path, &error)) {
            qWarning("open: %s", qPrintable(error));
            return false;
        }
        if (!FundSheetReader::readBestSheet(wb, sheet, &error)) {
            qWarning("read: %s", qPrintable(error));
            return false;
        }
        return true;
    }
};

void EditingTest::valueFromInput()
{
    using bh::core::valueFromInput;
    QCOMPARE(valueFromInput(QStringLiteral(" 1234 "), ColumnRole::Inventory), QVariant(qlonglong(1234)));
    QCOMPARE(valueFromInput(QStringLiteral("12,5"), ColumnRole::Price), QVariant(12.5));
    QCOMPARE(valueFromInput(QStringLiteral("44р10к"), ColumnRole::Price), QVariant(QStringLiteral("44р10к")));
    QCOMPARE(valueFromInput(QStringLiteral("84"), ColumnRole::Department), QVariant(qlonglong(84)));
    QCOMPARE(valueFromInput(QStringLiteral("63,3"), ColumnRole::Department), QVariant(QStringLiteral("63,3")));
    QCOMPARE(valueFromInput(QStringLiteral("2001"), ColumnRole::AuthorTitle), QVariant(QStringLiteral("2001")));
    QCOMPARE(valueFromInput(QStringLiteral("бр"), ColumnRole::Inventory), QVariant(QStringLiteral("бр")));
    QVERIFY(!valueFromInput(QStringLiteral("   "), ColumnRole::AuthorTitle).isValid());
    // Было число в «прочем» столбце — число и остаётся.
    QCOMPARE(valueFromInput(QStringLiteral("7"), ColumnRole::Other, QVariant(3.0)), QVariant(qlonglong(7)));
}

void EditingTest::idsSurviveReopen()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), work));

    QStringList ids;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        QVERIFY(CopyIds::load(wb).isEmpty());
        QCOMPARE(CopyIds::assign(&sheet, {}), sheet.records.size());
        QSet<QString> unique;
        for (const auto &r : sheet.records) {
            QVERIFY(r.id.startsWith(QStringLiteral("c-")));
            unique.insert(r.id);
            ids << r.id;
        }
        QCOMPARE(unique.size(), sheet.records.size());
        QString error;
        QVERIFY2(CopyIds::save(wb, sheet, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
    }

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, saved, &sheet));
    QCOMPARE(sheet.sheetName, QStringLiteral("Лист1"));  // служебный лист не выбран как фонд
    QVERIFY(wb.isVeryHidden(CopyIds::sheetName()));
    const auto entries = CopyIds::load(wb);
    QCOMPARE(entries.size(), ids.size());
    QCOMPARE(CopyIds::assign(&sheet, entries), 0);
    for (int i = 0; i < sheet.records.size(); ++i)
        QCOMPARE(sheet.records.at(i).id, ids.at(i));
}

void EditingTest::idsFollowShiftedRows()
{
    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), &sheet));
    CopyIds::assign(&sheet, {});

    QVector<CopyIds::Entry> entries;
    for (const auto &r : sheet.records)
        entries.push_back({r.id, sheet.sheetName, r.excelRow, CopyIds::fingerprint(sheet, r)});
    const QString firstId = sheet.records.at(0).id;
    const QString secondId = sheet.records.at(1).id;

    // Как будто в Excel вставили строку выше: все строки сдвинулись на 1.
    for (auto &e : entries)
        e.row += 1;
    for (auto &r : sheet.records)
        r.id.clear();
    QCOMPARE(CopyIds::assign(&sheet, entries), 0);
    QCOMPARE(sheet.records.at(0).id, firstId);
    QCOMPARE(sheet.records.at(1).id, secondId);

    // Поправили ячейку на месте: ID тот же (по номеру строки).
    for (auto &e : entries)
        e.row -= 1;
    const int author = sheet.columnIndex(ColumnRole::AuthorTitle);
    sheet.records[0].values[author] = QStringLiteral("Другое название");
    for (auto &r : sheet.records)
        r.id.clear();
    CopyIds::assign(&sheet, entries);
    QCOMPARE(sheet.records.at(0).id, firstId);
}

void EditingTest::editAddUndo()
{
    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, dataPath(QStringLiteral("fund_bobrinka.xlsx")), &sheet));
    CopyIds::assign(&sheet, {});
    const int count = sheet.records.size();
    const int author = sheet.columnIndex(ColumnRole::AuthorTitle);

    bh::models::FundTableModel model;
    QSignalSpy modified(&model, &bh::models::FundTableModel::modifiedChanged);
    model.setSheet(sheet);
    QVERIFY(!model.isModified());
    QVERIFY(!model.canUndo());

    const QString oldTitle = model.index(5, author).data().toString();
    QVector<QVariant> values = model.sheet().records.at(5).values;
    QVERIFY(!model.updateRecord(5, values));  // ничего не изменилось
    values[author] = QStringLiteral("Новое название");
    QVERIFY(model.updateRecord(5, values));
    QVERIFY(model.isModified());
    QCOMPARE(modified.count(), 1);
    QCOMPARE(model.index(5, author).data().toString(), QStringLiteral("Новое название"));
    QVERIFY(model.canUndo());

    QVector<QVariant> fresh(sheet.columns.size());
    fresh[author] = QStringLiteral("Тестов Т. Новая книга");
    const int row = model.addRecord(fresh);
    QCOMPARE(row, count);
    QCOMPARE(model.rowCount(), count + 1);
    QCOMPARE(model.newRecordCount(), 1);
    QVERIFY(!model.index(row, 0).data(bh::models::FundTableModel::IdRole).toString().isEmpty());
    QCOMPARE(model.rowForId(model.index(row, 0).data(bh::models::FundTableModel::IdRole).toString()), row);

    model.undo();  // убирает новую книгу
    QCOMPARE(model.rowCount(), count);
    QCOMPARE(model.newRecordCount(), 0);
    model.undo();  // возвращает название
    QCOMPARE(model.index(5, author).data().toString(), oldTitle);
    QVERIFY(!model.canUndo());
    QVERIFY(!model.isModified());
}

void EditingTest::writeAndReopen()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), work));

    int count = 0;
    int lastExcelRow = 0;
    QString editedId;
    QString newId;
    int author = -1;
    int inventory = -1;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        CopyIds::assign(&sheet, {});
        count = sheet.records.size();
        lastExcelRow = sheet.records.last().excelRow;
        author = sheet.columnIndex(ColumnRole::AuthorTitle);
        inventory = sheet.columnIndex(ColumnRole::Inventory);

        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QVector<QVariant> values = model.sheet().records.at(10).values;
        values[author] = QStringLiteral("Исправленное название");
        QVERIFY(model.updateRecord(10, values));
        editedId = model.sheet().records.at(10).id;

        QVector<QVariant> fresh(sheet.columns.size());
        fresh[author] = QStringLiteral("Тестов Т. Новая книга");
        fresh[inventory] = qlonglong(999001);
        const int row = model.addRecord(fresh);
        newId = model.sheet().records.at(row).id;

        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
        model.markSaved();
        QVERIFY(!model.isModified());
        QCOMPARE(model.sheet().records.at(row).excelRow, lastExcelRow + 1);
    }

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, saved, &sheet));
    QCOMPARE(sheet.records.size(), count + 1);
    QCOMPARE(CopyIds::assign(&sheet, CopyIds::load(wb)), 0);

    const auto &added = sheet.records.last();
    QCOMPARE(added.excelRow, lastExcelRow + 1);
    QCOMPARE(added.id, newId);
    QCOMPARE(bh::core::displayText(added.values.at(author)), QStringLiteral("Тестов Т. Новая книга"));
    QCOMPARE(bh::core::displayText(added.values.at(inventory)), QStringLiteral("999001"));
    QCOMPARE(sheet.records.at(10).id, editedId);
    QCOMPARE(bh::core::displayText(sheet.records.at(10).values.at(author)),
             QStringLiteral("Исправленное название"));
    // Итоговые строки уехали вниз, а не попали в записи.
    for (const auto &r : sheet.records)
        QVERIFY(!bh::core::displayText(r.values.at(author)).startsWith(QStringLiteral("По документам")));
}

void EditingTest::withdrawUndoRestore()
{
    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, dataPath(QStringLiteral("fund_bobrinka.xlsx")), &sheet));
    CopyIds::assign(&sheet, {});
    const int count = sheet.records.size();

    bh::models::FundTableModel model;
    model.setSheet(sheet);
    bh::models::FundFilterProxy active;
    active.setSourceModel(&model);
    active.setStatusFilter(bh::models::FundFilterProxy::StatusFilter::Active);
    active.setDynamicSortFilter(true);
    bh::models::FundFilterProxy withdrawn;
    withdrawn.setSourceModel(&model);
    withdrawn.setStatusFilter(bh::models::FundFilterProxy::StatusFilter::Withdrawn);
    withdrawn.setDynamicSortFilter(true);
    QCOMPARE(active.rowCount(), count);
    QCOMPARE(withdrawn.rowCount(), 0);

    const QDate date(2026, 11, 23);
    QCOMPARE(model.withdraw({3, 4}, date, QStringLiteral(" ветхость "), QStringLiteral("акт №5")), 2);
    QVERIFY(model.isWithdrawn(3));
    QVERIFY(model.isModified());
    QCOMPARE(active.rowCount(), count - 2);
    QCOMPARE(withdrawn.rowCount(), 2);
    const int status = model.sheet().columnIndex(ColumnRole::Status);
    const int dateCol = model.sheet().columnIndex(ColumnRole::WithdrawDate);
    const int reason = model.sheet().columnIndex(ColumnRole::WithdrawReason);
    QCOMPARE(model.index(3, status).data().toString(), QStringLiteral("Выбыло 23.11.2026, ветхость"));
    QCOMPARE(model.index(3, dateCol).data().toString(), QStringLiteral("23.11.2026"));
    QCOMPARE(model.index(4, reason).data().toString(), QStringLiteral("ветхость"));
    QCOMPARE(model.undoText(), QStringLiteral("Отменить выбытие 2 экз."));

    // Уже выбывший экземпляр второй раз не списывается.
    QCOMPARE(model.withdraw({3}, date, QStringLiteral("утеря"), {}), 0);

    // Сумма считается только по действующим.
    const int price = model.sheet().columnIndex(ColumnRole::Price);
    const int quantity = model.sheet().columnIndex(ColumnRole::Quantity);
    QCOMPARE(active.totals(price, quantity).rows, count - 2);

    model.undo();
    QVERIFY(!model.isWithdrawn(3));
    QCOMPARE(withdrawn.rowCount(), 0);
    QVERIFY(!model.isModified());

    QCOMPARE(model.withdraw({7}, date, QStringLiteral("утеря"), {}), 1);
    QCOMPARE(model.restore({7, 8}), 1);  // 8 не выбывал
    QVERIFY(!model.isWithdrawn(7));
    QVERIFY(model.index(7, status).data().toString().isEmpty());
    model.undo();  // отмена возврата: снова выбыл
    QVERIFY(model.isWithdrawn(7));
    QCOMPARE(model.index(7, reason).data().toString(), QStringLiteral("утеря"));
}

void EditingTest::withdrawWriteAndReopen()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    const QString saved2 = tmp.filePath(QStringLiteral("saved2.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), work));

    QString withdrawnId;
    int withdrawnRow = 0;
    int statusExcelCol = 0;
    int count = 0;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        CopyIds::assign(&sheet, {});
        count = sheet.records.size();
        const int status = sheet.columnIndex(ColumnRole::Status);
        QVERIFY(status >= 0);
        QVERIFY(!sheet.columns.at(status).inFile);
        statusExcelCol = sheet.columns.at(status).excelColumn;
        QVERIFY(statusExcelCol > 1);

        bh::models::FundTableModel model;
        model.setSheet(sheet);
        // Правка другой книги и новая книга в том же сохранении.
        QVector<QVariant> fresh(sheet.columns.size());
        fresh[sheet.columnIndex(ColumnRole::AuthorTitle)] = QStringLiteral("Тестов Т. Новая книга");
        fresh[sheet.columnIndex(ColumnRole::Inventory)] = qlonglong(999002);
        const int added = model.addRecord(fresh);
        QCOMPARE(model.withdraw({20, added}, QDate(2026, 11, 23), QStringLiteral("утеря"), QStringLiteral("акт 1")), 2);
        withdrawnId = model.sheet().records.at(20).id;
        withdrawnRow = model.sheet().records.at(20).excelRow;

        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
        model.markSaved();
        QCOMPARE(wb.cellValue(sheet.sheetName, sheet.headerRow, statusExcelCol).toString(), QStringLiteral("Статус"));
    }

    FundSheet sheet;
    {
        XlsxWorkbook wb;
        QVERIFY(openSheet(wb, saved, &sheet));
        QCOMPARE(sheet.records.size(), count + 1);
        // «Статус» теперь в файле, на том же месте.
        const int status = sheet.columnIndex(ColumnRole::Status);
        QVERIFY(status >= 0);
        QVERIFY(sheet.columns.at(status).inFile);
        QCOMPARE(sheet.columns.at(status).excelColumn, statusExcelCol);
        QCOMPARE(wb.cellValue(sheet.sheetName, withdrawnRow, statusExcelCol).toString(),
                 QStringLiteral("Выбыло 23.11.2026, утеря"));
        // Прочие строки без статуса.
        QVERIFY(wb.cellValue(sheet.sheetName, withdrawnRow + 1, statusExcelCol).toString().isEmpty());

        QCOMPARE(CopyIds::assign(&sheet, CopyIds::load(wb)), 0);
        int withdrawnCount = 0;
        int row = -1;
        for (int i = 0; i < sheet.records.size(); ++i) {
            if (sheet.isWithdrawn(i)) {
                ++withdrawnCount;
                if (sheet.records.at(i).id == withdrawnId)
                    row = i;
            }
        }
        QCOMPARE(withdrawnCount, 2);
        QVERIFY(row >= 0);
        QCOMPARE(sheet.records.at(row).values.at(sheet.columnIndex(ColumnRole::WithdrawDate)).toDate(),
                 QDate(2026, 11, 23));
        QCOMPARE(bh::core::displayText(sheet.records.at(row).values.at(sheet.columnIndex(ColumnRole::WithdrawNote))),
                 QStringLiteral("акт 1"));
        QVERIFY(sheet.isWithdrawn(sheet.records.size() - 1));  // новая книга тоже выбыла

        // Вернуть в фонд и сохранить ещё раз.
        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QCOMPARE(model.restore({row}), 1);
        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved2, &error), qPrintable(error));
    }

    XlsxWorkbook wb;
    FundSheet again;
    QVERIFY(openSheet(wb, saved2, &again));
    CopyIds::assign(&again, CopyIds::load(wb));
    int withdrawnCount = 0;
    for (int i = 0; i < again.records.size(); ++i)
        withdrawnCount += again.isWithdrawn(i) ? 1 : 0;
    QCOMPARE(withdrawnCount, 1);
    QVERIFY(wb.cellValue(again.sheetName, withdrawnRow, statusExcelCol).toString().isEmpty());
}

void EditingTest::report()
{
    XlsxWorkbook source;
    FundSheet sheet;
    QVERIFY(openSheet(source, dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), &sheet));
    CopyIds::assign(&sheet, {});
    const int author = sheet.columnIndex(ColumnRole::AuthorTitle);
    const int price = sheet.columnIndex(ColumnRole::Price);

    // Три экземпляра: цена числом, цена «NрMк» и строка без цены (если найдётся).
    QVector<int> rows;
    int textPrice = -1;
    int noPrice = -1;
    for (int i = 0; i < sheet.records.size(); ++i) {
        const QVariant p = sheet.records.at(i).values.at(price);
        const QString t = bh::core::displayText(p);
        double rub = 0;
        if (textPrice < 0 && p.type() == QVariant::String && bh::core::parseRubles(t, &rub) && t.contains(QStringLiteral("р")))
            textPrice = i;
        if (noPrice < 0 && !bh::core::priceInRubles(p, &rub))
            noPrice = i;
    }
    QVERIFY(textPrice > 0 && noPrice > 0 && textPrice != noPrice);
    int active = 1;
    while (active == textPrice || active == noPrice)
        ++active;
    // active — не выбыл, повтор textPrice — дубль: в отчёт не попадают.
    rows << 0 << textPrice << noPrice << active << textPrice;

    bh::models::FundTableModel model;
    model.setSheet(sheet);
    QCOMPARE(model.withdraw({0, textPrice, noPrice}, QDate(2026, 11, 20), QStringLiteral("ветхость"),
                            QStringLiteral("акт № 3")), 3);

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    // Кириллица в пути, как в «Документы\\BiblioHelper\\Отчёты».
    const QString path = tmp.filePath(QStringLiteral("Отчёты/Выбывшие 2026-11-23.xlsx"));
    QVERIFY(QDir(tmp.path()).mkpath(QStringLiteral("Отчёты")));
    bh::core::WithdrawalReport report;
    report.libraryName = QStringLiteral("Победовской библиотеки-фил. №16");
    report.year = 2026;
    report.records = rows;
    QString error;
    QVERIFY2(report.write(path, model.sheet(), &error), qPrintable(error));

    XlsxWorkbook wb;
    QVERIFY2(wb.open(path, &error), qPrintable(error));
    const QString s = wb.sheetNames().first();
    QCOMPARE(s, bh::core::WithdrawalReport::sheetName());
    // Шапка по образцу.
    QCOMPARE(wb.cellValue(s, 1, 1).toString(), QStringLiteral("СПИСОК"));
    QCOMPARE(wb.cellValue(s, 2, 1).toString(),
             QStringLiteral("литературы на списание по инвентарной книге Победовской библиотеки-фил. №16 2026"));
    const QStringList titles = bh::core::WithdrawalReport::columnTitles();
    QCOMPARE(titles, (QStringList{QStringLiteral("№ п/п"), QStringLiteral("Автор книги и название"),
                                  QStringLiteral("Инв. №"), QStringLiteral("Кол-во"), QStringLiteral("Цена"),
                                  QStringLiteral("Год"), QStringLiteral("Отдел")}));
    for (int c = 0; c < titles.size(); ++c)
        QCOMPARE(wb.cellValue(s, 3, c + 1).toString(), titles.at(c));

    const auto &sheetData = model.sheet();
    auto fundText = [&](int record, ColumnRole role) {
        return bh::core::displayText(sheetData.records.at(record).values.at(sheetData.columnIndex(role)));
    };
    double expected = 0;
    for (int i = 0; i < 3; ++i) {
        const auto &record = sheetData.records.at(rows.at(i));
        const int r = 4 + i;
        QCOMPARE(wb.cellValue(s, r, 1).toInt(), i + 1);
        QCOMPARE(bh::core::displayText(wb.cellValue(s, r, 2)), bh::core::displayText(record.values.at(author)));
        QCOMPARE(bh::core::displayText(wb.cellValue(s, r, 3)), fundText(rows.at(i), ColumnRole::Inventory));
        QCOMPARE(wb.cellValue(s, r, 4).toInt(), 1);
        // «Год» — год издания, отдел — как в фонде.
        QCOMPARE(bh::core::displayText(wb.cellValue(s, r, 6)), fundText(rows.at(i), ColumnRole::Year));
        QCOMPARE(bh::core::displayText(wb.cellValue(s, r, 7)), fundText(rows.at(i), ColumnRole::Department));
        double rub = 0;
        if (bh::core::priceInRubles(record.values.at(price), &rub)) {
            QVERIFY(qAbs(wb.cellValue(s, r, 5).toDouble() - rub) < 1e-9);
            expected += rub;
        }
    }
    // «Сорок четыре рубля десять копеек» стали числом.
    double rub = 0;
    QVERIFY(bh::core::parseRubles(bh::core::displayText(sheetData.records.at(textPrice).values.at(price)), &rub));
    QCOMPARE(wb.cellValue(s, 5, 5).toDouble(), rub);
    // Без цены — как в фонде.
    QCOMPARE(bh::core::displayText(wb.cellValue(s, 6, 5)),
             bh::core::displayText(sheetData.records.at(noPrice).values.at(price)));
    // Итог.
    QCOMPARE(wb.cellValue(s, 7, 2).toString(), QStringLiteral("Итого: 3 экз."));
    QCOMPARE(wb.cellValue(s, 7, 4).toInt(), 3);
    QVERIFY(qAbs(wb.cellValue(s, 7, 5).toDouble() - expected) < 1e-6);
    QVERIFY(wb.cellValue(s, 8, 2).toString().isEmpty());
    wb.close();

    // Печать: книжная A4, шапка таблицы на каждой странице.
    QProcess unzip;
    unzip.start(QStringLiteral("unzip"), {QStringLiteral("-p"), path, QStringLiteral("xl/workbook.xml"),
                                          QStringLiteral("xl/worksheets/sheet1.xml")});
    if (unzip.waitForFinished() && unzip.exitCode() == 0) {
        const QString xml = QString::fromUtf8(unzip.readAllStandardOutput());
        QVERIFY(xml.contains(QStringLiteral("_xlnm.Print_Titles")));
        QVERIFY(xml.contains(QStringLiteral("$3:$3")));
        QVERIFY(xml.contains(QStringLiteral("orientation=\"portrait\"")));
        QVERIFY(xml.contains(QStringLiteral("<mergeCell ref=\"A1:G1\"")));
    }
}

void EditingTest::archive()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    const QString cleaned = tmp.filePath(QStringLiteral("cleaned.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bobrinka.xlsx")), work));

    // Строки Excel: 10 (обычная), 2254 (на неё ссылается G24: =$G$2254), 8245 (последняя, в =SUM).
    const QVector<int> excelRows{10, 2254, 8245};
    QStringList titles;
    QString cachedG24;
    int count = 0;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        CopyIds::assign(&sheet, {});
        count = sheet.records.size();
        QCOMPARE(wb.cellFormula(sheet.sheetName, 24, 7), QStringLiteral("$G$2254"));
        QCOMPARE(wb.cellFormula(sheet.sheetName, 8246, 4), QStringLiteral("SUM(D3:D8245)"));
        cachedG24 = bh::core::displayText(wb.cellValue(sheet.sheetName, 24, 7));
        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QVector<int> rows;
        for (int i = 0; i < sheet.records.size(); ++i) {
            if (excelRows.contains(sheet.records.at(i).excelRow)) {
                rows << i;
                titles << bh::core::displayText(sheet.records.at(i).values.at(sheet.columnIndex(ColumnRole::AuthorTitle)));
            }
        }
        QCOMPARE(rows.size(), 3);
        QCOMPARE(model.withdraw(rows, QDate(2026, 11, 23), QStringLiteral("ветхость"), {}), 3);
        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
    }

    QStringList ids;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, saved, &sheet));
        CopyIds::assign(&sheet, CopyIds::load(wb));
        QVector<int> withdrawn;
        for (int i = 0; i < sheet.records.size(); ++i) {
            if (sheet.isWithdrawn(i))
                withdrawn << i;
            else if (ids.size() < 20)
                ids << sheet.records.at(i).id;
        }
        QCOMPARE(withdrawn.size(), 3);
        QString error;
        QCOMPARE(bh::core::WithdrawalArchive::archive(wb, &sheet, withdrawn, &error), 3);
        QCOMPARE(sheet.records.size(), count - 3);
        QVERIFY2(wb.saveAs(cleaned, &error), qPrintable(error));
    }

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, cleaned, &sheet));
    QCOMPARE(sheet.sheetName, QStringLiteral("Лист1"));  // архив не считается фондом
    QCOMPARE(sheet.records.size(), count - 3);
    QCOMPARE(CopyIds::assign(&sheet, CopyIds::load(wb)), 0);
    for (int i = 0; i < ids.size(); ++i)
        QCOMPARE(sheet.records.at(i).id, ids.at(i));
    for (int i = 0; i < sheet.records.size(); ++i)
        QVERIFY(!sheet.isWithdrawn(i));

    const QString s = sheet.sheetName;
    // Итог сжался на 3 строки и уехал вверх.
    QCOMPARE(wb.cellFormula(s, 8243, 4), QStringLiteral("SUM(D3:D8242)"));
    // G24 → G23: ссылался на удалённую строку — стал значением.
    QVERIFY(!wb.cellHasFormula(s, 23, 7));
    QCOMPARE(bh::core::displayText(wb.cellValue(s, 23, 7)), cachedG24);
    // G27 (=$G$2250) → G26 и =$G$2248 (удалены 10 и 2254 → минус одна строка выше 2250).
    QCOMPARE(wb.cellFormula(s, 26, 7), QStringLiteral("$G$2249"));

    // Архив: заголовок и три строки по порядку, со статусом.
    QVERIFY(wb.sheetNames().contains(bh::core::archiveSheetName()));
    const QString a = bh::core::archiveSheetName();
    QCOMPARE(bh::core::displayText(wb.cellValue(a, 1, 2)), QStringLiteral("автор книги и название"));
    for (int i = 0; i < 3; ++i)
        QCOMPARE(bh::core::displayText(wb.cellValue(a, 2 + i, 2)), titles.at(i));
    const int statusCol = sheet.columns.at(sheet.columnIndex(ColumnRole::Status)).excelColumn;
    QCOMPARE(wb.cellValue(a, 2, statusCol).toString(), QStringLiteral("Выбыло 23.11.2026, ветхость"));
    QVERIFY(wb.cellValue(a, 5, 2).toString().isEmpty());
}

void EditingTest::bookGroups()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), work));

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, work, &sheet));
    CopyIds::assign(&sheet, {});
    const int author = sheet.columnIndex(ColumnRole::AuthorTitle);

    // Ключ: точки, пробелы и регистр не важны, год важен.
    bh::core::FundRecord a = sheet.records.first();
    bh::core::FundRecord b = a;
    a.values[author] = QStringLiteral("Абрамов Ф. Братья и сестры");
    b.values[author] = QStringLiteral("Абрамов.Ф.      Братья  и   сёстры.");
    QCOMPARE(bh::core::bookKey(sheet, a), bh::core::bookKey(sheet, b));
    const int year = sheet.columnIndex(ColumnRole::Year);
    QVERIFY(year >= 0);
    b.values[year] = 1901;
    a.values[year] = 1987;
    QVERIFY(bh::core::bookKey(sheet, a) != bh::core::bookKey(sheet, b));

    const auto groups = bh::core::suggestBookGroups(sheet);
    QVERIFY(!groups.isEmpty());
    int copies = 0;
    for (const auto &g : groups) {
        QVERIFY(g.size() >= 2);
        copies += g.size();
        for (int r : g)
            QCOMPARE(bh::core::bookKey(sheet, sheet.records.at(r)), bh::core::bookKey(sheet, sheet.records.at(g.first())));
    }
    qInfo("groups: %d, copies in them: %d of %d", int(groups.size()), copies, int(sheet.records.size()));

    bh::models::FundTableModel model;
    model.setSheet(sheet);
    bh::models::FundFilterProxy proxy;
    proxy.setSourceModel(&model);
    proxy.setStatusFilter(bh::models::FundFilterProxy::StatusFilter::Active);
    proxy.setGroupBooks(true);
    proxy.sort(-1);
    const int rowsBefore = proxy.rowCount();

    // Объединение всех групп одним действием; отмена возвращает как было.
    QCOMPARE(model.mergeBooks(groups), int(groups.size()));
    QVERIFY(model.isModified());
    QCoreApplication::processEvents();  // прокси пересчитывает книги после изменений
    QCOMPARE(proxy.rowCount(), rowsBefore - copies + int(groups.size()));
    QCOMPARE(proxy.shownSourceRows().size(), rowsBefore);  // экземпляры никуда не делись
    const QVector<int> first = groups.first();
    QVERIFY(proxy.isCollapsedBook(first.first()));
    QCOMPARE(proxy.shownCopies(first.first()), first);
    // Экземпляры книги стоят подряд после раскрытия.
    proxy.expandBooks({first.first()});
    const QModelIndex head = proxy.mapFromSource(model.index(first.first(), 0));
    QVERIFY(proxy.isBookRow(head));
    for (int i = 1; i < first.size(); ++i)
        QCOMPARE(proxy.mapToSource(proxy.index(head.row() + i, 0)).row(), first.at(i));
    QVERIFY(bh::core::suggestBookGroups(model.sheet()).isEmpty());

    model.undo();
    QCoreApplication::processEvents();
    QCOMPARE(proxy.rowCount(), rowsBefore);
    QVERIFY(model.bookIdOf(first.first()).isEmpty());

    // Объединение, разделение одного экземпляра, сохранение и повторное открытие.
    QCOMPARE(model.mergeBooks(groups), int(groups.size()));
    QVector<int> three;
    for (const auto &g : groups) {
        if (g.size() >= 3) {
            three = g;
            break;
        }
    }
    const QVector<int> pair = groups.first().size() == 2 ? groups.first() : QVector<int>();
    if (!three.isEmpty()) {
        QCOMPARE(model.splitBooks({three.last()}), 1);
        QVERIFY(model.bookIdOf(three.last()).isEmpty());
        QCOMPARE(model.bookRows(model.bookIdOf(three.first())).size(), three.size() - 1);
    }
    if (!pair.isEmpty()) {
        // От книги из двух экземпляров после разделения не остаётся книги.
        QCOMPARE(model.splitBooks({pair.last()}), 1);
        QVERIFY(model.bookIdOf(pair.first()).isEmpty());
    }
    // Ручное объединение двух разных книг.
    QCOMPARE(model.mergeBooks({{0, 1}}), 1);
    QCOMPARE(model.bookIdOf(0), model.bookIdOf(1));

    QString error;
    QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
    QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
    const FundSheet before = model.sheet();

    XlsxWorkbook reopened;
    FundSheet again;
    QVERIFY(openSheet(reopened, saved, &again));
    CopyIds::assign(&again, CopyIds::load(reopened));
    QCOMPARE(again.records.size(), before.records.size());
    int grouped = 0;
    for (int r = 0; r < again.records.size(); ++r) {
        QCOMPARE(again.records.at(r).id, before.records.at(r).id);
        QCOMPARE(again.records.at(r).bookId, before.records.at(r).bookId);
        grouped += again.records.at(r).bookId.isEmpty() ? 0 : 1;
    }
    QVERIFY(grouped > 0);
    QCOMPARE(bh::core::countBooks(again, {0, 1}), 1);
}


void EditingTest::nextInventoryNumber()
{
    using bh::core::nextInventoryNumber;
    QCOMPARE(nextInventoryNumber(QVariant(qlonglong(33516))), QVariant(qlonglong(33517)));
    QCOMPARE(nextInventoryNumber(QVariant(33516.0)), QVariant(qlonglong(33517)));
    QCOMPARE(nextInventoryNumber(QVariant(QStringLiteral("33516-1"))), QVariant(QStringLiteral("33516-2")));
    QCOMPARE(nextInventoryNumber(QVariant(QStringLiteral("0099"))), QVariant(QStringLiteral("0100")));
    QCOMPARE(nextInventoryNumber(QVariant(QStringLiteral("бр 12"))), QVariant(QStringLiteral("бр 13")));
    QCOMPARE(nextInventoryNumber(QVariant(QStringLiteral("б/н"))), QVariant(QStringLiteral("б/н")));
}

void EditingTest::addCopies()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), work));

    int count = 0;
    int lastExcelRow = 0;
    int author = -1;
    int inventory = -1;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        CopyIds::assign(&sheet, {});
        count = sheet.records.size();
        lastExcelRow = sheet.records.last().excelRow;
        author = sheet.columnIndex(ColumnRole::AuthorTitle);
        inventory = sheet.columnIndex(ColumnRole::Inventory);

        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QVector<QVector<QVariant>> copies;
        for (int i = 0; i < 4; ++i) {
            QVector<QVariant> values(sheet.columns.size());
            values[author] = QStringLiteral("Тестов Т. Четыре экземпляра");
            values[inventory] = qlonglong(999100 + i);
            copies.push_back(values);
        }
        const int first = model.addRecords(copies, true);
        QCOMPARE(first, count);
        QCOMPARE(model.rowCount(), count + 4);
        const QString book = model.bookIdOf(first);
        QVERIFY(!book.isEmpty());
        QCOMPARE(model.bookRows(book).size(), 4);

        // Отмена убирает все четыре строки разом.
        model.undo();
        QCOMPARE(model.rowCount(), count);
        QVERIFY(!model.isModified());
        QVERIFY(model.bookRows(book).isEmpty());

        model.addRecords(copies, true);
        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
        model.markSaved();
    }

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, saved, &sheet));
    QCOMPARE(sheet.records.size(), count + 4);
    QCOMPARE(CopyIds::assign(&sheet, CopyIds::load(wb)), 0);
    QString book;
    for (int i = 0; i < 4; ++i) {
        const auto &record = sheet.records.at(count + i);
        QCOMPARE(record.excelRow, lastExcelRow + 1 + i);
        QCOMPARE(bh::core::displayText(record.values.at(inventory)), QString::number(999100 + i));
        QVERIFY(!record.bookId.isEmpty());
        if (i == 0)
            book = record.bookId;
        QCOMPARE(record.bookId, book);
    }
}

void EditingTest::noteFields()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    const QString saved2 = tmp.filePath(QStringLiteral("saved2.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bogdanovka_2025.xlsx")), work));

    int noteExcelCol = 0;
    int count = 0;
    QString sheetName;
    int headerRow = 0;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        CopyIds::assign(&sheet, {});
        count = sheet.records.size();
        sheetName = sheet.sheetName;
        headerRow = sheet.headerRow;
        const int columns = sheet.columns.size();

        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QVERIFY(model.noteTitleError(QStringLiteral("Где стоит")).isEmpty());
        // Такой столбец уже есть.
        QVERIFY(!model.noteTitleError(model.sheet().columns.at(0).title.toUpper()).isEmpty());
        QVERIFY(model.noteTitleError(QStringLiteral("  ")).size() > 0);

        const int note = model.addNoteColumn(QStringLiteral("Примечание"));
        QCOMPARE(note, columns);
        QCOMPARE(model.columnCount(), columns + 1);
        QVERIFY(model.isModified());
        noteExcelCol = model.sheet().columns.at(note).excelColumn;
        // Пока «Статуса» в файле нет, он сдвигается за новое поле.
        const int status = model.sheet().columnIndex(ColumnRole::Status);
        QCOMPARE(model.sheet().columns.at(status).excelColumn, noteExcelCol + 1);
        QCOMPARE(model.addNoteColumn(QStringLiteral("примечание")), -1);

        // Пустое поле можно убрать, а заполненное — нет.
        const int spare = model.addNoteColumn(QStringLiteral("Лишнее"));
        QVERIFY(spare > note);
        QVERIFY(model.removeNoteColumn(spare));
        QCOMPARE(model.columnCount(), columns + 1);

        QVector<QVariant> values = model.sheet().records.at(5).values;
        values[note] = QStringLiteral("на верхней полке");
        QVERIFY(model.updateRecord(5, values));
        QVERIFY(!model.removeNoteColumn(note));
        QCOMPARE(model.filledCount(note), 1);

        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
        model.markSaved();
        QVERIFY(!model.isModified());
    }

    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, saved, &sheet));
        QCOMPARE(sheet.records.size(), count);
        QCOMPARE(wb.cellValue(sheetName, headerRow, noteExcelCol).toString(), QStringLiteral("Примечание"));
        const QVector<int> notes = sheet.noteColumns();
        QCOMPARE(notes.size(), 1);
        const int note = notes.first();
        QVERIFY(sheet.columns.at(note).inFile);
        QCOMPARE(sheet.columns.at(note).excelColumn, noteExcelCol);
        QCOMPARE(bh::core::displayText(sheet.records.at(5).values.at(note)), QStringLiteral("на верхней полке"));
        // Прочитанное поле — снова поле для примечаний; «Статус» по-прежнему за ним.
        QCOMPARE(sheet.columns.at(sheet.columnIndex(ColumnRole::Status)).excelColumn, noteExcelCol + 1);

        CopyIds::assign(&sheet, CopyIds::load(wb));
        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QVERIFY(model.renameNoteColumn(note, QStringLiteral("Где стоит")));
        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved2, &error), qPrintable(error));
    }

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, saved2, &sheet));
    QCOMPARE(wb.cellValue(sheetName, headerRow, noteExcelCol).toString(), QStringLiteral("Где стоит"));
    QCOMPARE(sheet.noteColumns().size(), 1);
    QCOMPARE(sheet.columns.at(sheet.noteColumns().first()).title, QStringLiteral("Где стоит"));
}

void EditingTest::noteFieldBeforePendingStatus()
{
    // Выбытие и новое поле в одном сохранении: оба столбца в Excel, по порядку.
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString work = tmp.filePath(QStringLiteral("work.xlsx"));
    const QString saved = tmp.filePath(QStringLiteral("saved.xlsx"));
    QVERIFY(QFile::copy(dataPath(QStringLiteral("fund_bobrinka.xlsx")), work));

    int noteExcelCol = 0;
    int statusExcelCol = 0;
    {
        XlsxWorkbook wb;
        FundSheet sheet;
        QVERIFY(openSheet(wb, work, &sheet));
        CopyIds::assign(&sheet, {});
        bh::models::FundTableModel model;
        model.setSheet(sheet);
        QCOMPARE(model.withdraw({3}, QDate(2026, 11, 29), QStringLiteral("ветхость"), {}), 1);
        const int note = model.addNoteColumn(QStringLiteral("Где стоит"));
        QVERIFY(note >= 0);
        // Добавленные после выбытия значения отмены не ломаются.
        model.undo();
        QVERIFY(model.isModified());  // поле осталось
        QCOMPARE(model.withdraw({3}, QDate(2026, 11, 29), QStringLiteral("ветхость"), {}), 1);
        noteExcelCol = model.sheet().columns.at(note).excelColumn;
        statusExcelCol = model.sheet().columns.at(model.sheet().columnIndex(ColumnRole::Status)).excelColumn;
        QCOMPARE(statusExcelCol, noteExcelCol + 1);
        QString error;
        QVERIFY2(model.writeChanges(wb, &error), qPrintable(error));
        QVERIFY2(wb.saveAs(saved, &error), qPrintable(error));
    }

    XlsxWorkbook wb;
    FundSheet sheet;
    QVERIFY(openSheet(wb, saved, &sheet));
    QCOMPARE(wb.cellValue(sheet.sheetName, sheet.headerRow, noteExcelCol).toString(), QStringLiteral("Где стоит"));
    QCOMPARE(wb.cellValue(sheet.sheetName, sheet.headerRow, statusExcelCol).toString(), QStringLiteral("Статус"));
    const int status = sheet.columnIndex(ColumnRole::Status);
    QVERIFY(sheet.columns.at(status).inFile);
    QCOMPARE(sheet.columns.at(status).excelColumn, statusExcelCol);
    QCOMPARE(sheet.noteColumns().size(), 1);
}

QTEST_GUILESS_MAIN(EditingTest)
#include "test_editing.moc"
