#include "withdrawal_report.h"

#include <QTemporaryDir>
#include <QSet>

#include "io/xlsx_workbook.h"

#include "xlsxdocument.h"
#include "xlsxformat.h"

namespace bh::core {

namespace {

void setError(QString *error, const QString &text)
{
    if (error)
        *error = text;
}

// Столбцы списка (с 1).
constexpr int kNumber = 1;
constexpr int kAuthor = 2;
constexpr int kInventory = 3;
constexpr int kQuantity = 4;
constexpr int kPrice = 5;
constexpr int kYear = 6;
constexpr int kDepartment = 7;
constexpr int kLastColumn = kDepartment;
constexpr int kHeaderRow = 3;

QXlsx::Format cellFormat(bool bold = false)
{
    QXlsx::Format f;
    f.setFontName(QStringLiteral("Times New Roman"));
    f.setFontSize(12);
    f.setFontBold(bold);
    f.setBorderStyle(QXlsx::Format::BorderThin);
    f.setVerticalAlignment(QXlsx::Format::AlignVCenter);
    return f;
}

} // namespace

QString WithdrawalReport::sheetName()
{
    return QStringLiteral("Списание");
}

QStringList WithdrawalReport::columnTitles()
{
    return {QStringLiteral("№ п/п"),
            QStringLiteral("Автор книги и название"),
            QStringLiteral("Инв. №"),
            QStringLiteral("Кол-во"),
            QStringLiteral("Цена"),
            QStringLiteral("Год"),
            QStringLiteral("Отдел")};
}

QString WithdrawalReport::subtitle() const
{
    QString text = QStringLiteral("литературы на списание по инвентарной книге");
    const QString library = libraryName.simplified();
    if (!library.isEmpty())
        text += QLatin1Char(' ') + library;
    if (year > 0)
        text += QLatin1Char(' ') + QString::number(year);
    return text;
}

bool WithdrawalReport::write(const QString &path, const FundSheet &sheet, QString *error) const
{
    const int author = sheet.columnIndex(ColumnRole::AuthorTitle);
    const int inventory = sheet.columnIndex(ColumnRole::Inventory);
    const int price = sheet.columnIndex(ColumnRole::Price);
    const int quantity = sheet.columnIndex(ColumnRole::Quantity);
    const int year = sheet.columnIndex(ColumnRole::Year);
    const int department = sheet.columnIndex(ColumnRole::Department);
    auto value = [](const FundRecord &record, int column) {
        return column >= 0 && column < record.values.size() ? record.values.at(column) : QVariant();
    };
    // Как в фонде: число остаётся числом, «б/н», «д» — текстом.
    auto asIs = [&](const FundRecord &record, int column) {
        const QVariant v = value(record, column);
        return v.isValid() && !v.isNull() ? v : QVariant(QString());
    };

    QXlsx::Document doc;
    doc.renameSheet(doc.currentWorksheet()->sheetName(), sheetName());
    const QStringList titles = columnTitles();

    // Шапка: «СПИСОК» и строка с библиотекой и годом — по центру над таблицей.
    QXlsx::Format title;
    title.setFontName(QStringLiteral("Times New Roman"));
    title.setFontSize(14);
    title.setFontBold(true);
    title.setHorizontalAlignment(QXlsx::Format::AlignHCenter);
    title.setVerticalAlignment(QXlsx::Format::AlignVCenter);
    doc.write(1, 1, QStringLiteral("СПИСОК"), title);
    doc.mergeCells(QXlsx::CellRange(1, 1, 1, kLastColumn), title);
    QXlsx::Format sub = title;
    sub.setFontSize(12);
    sub.setTextWrap(true);
    const QString subText = subtitle();
    doc.write(2, 1, subText, sub);
    doc.mergeCells(QXlsx::CellRange(2, 1, 2, kLastColumn), sub);
    // Объединённые ячейки Excel не растягивает по тексту сам.
    doc.setRowHeight(2, subText.size() > 80 ? 33 : 17);

    QXlsx::Format header = cellFormat(true);
    header.setHorizontalAlignment(QXlsx::Format::AlignHCenter);
    header.setTextWrap(true);
    for (int c = 0; c < kLastColumn; ++c)
        doc.write(kHeaderRow, c + 1, titles.at(c), header);

    QXlsx::Format text = cellFormat();
    text.setTextWrap(true);
    QXlsx::Format right = cellFormat();
    right.setHorizontalAlignment(QXlsx::Format::AlignRight);
    QXlsx::Format rightWrap = right;
    rightWrap.setTextWrap(true);
    QXlsx::Format centered = cellFormat();
    centered.setHorizontalAlignment(QXlsx::Format::AlignHCenter);
    QXlsx::Format money = right;
    money.setNumberFormat(QStringLiteral("0.00"));

    int row = kHeaderRow;
    int count = 0;
    double copiesTotal = 0;
    double sum = 0;
    QSet<int> seen;
    for (int index : records) {
        if (index < 0 || index >= sheet.records.size() || !sheet.isWithdrawn(index) || seen.contains(index))
            continue;
        seen.insert(index);
        const FundRecord &record = sheet.records.at(index);
        ++row;
        ++count;
        doc.write(row, kNumber, count, right);
        doc.write(row, kAuthor, displayText(value(record, author)), text);
        doc.write(row, kInventory, asIs(record, inventory), right);
        double copies = value(record, quantity).toDouble();
        if (copies <= 0)
            copies = 1;
        copiesTotal += copies;
        doc.write(row, kQuantity, copies, centered);
        double rubles = 0;
        if (priceInRubles(value(record, price), &rubles)) {
            sum += rubles * copies;
            doc.write(row, kPrice, rubles, money);
        } else {
            // «б/ц», «нет» — как в фонде.
            doc.write(row, kPrice, displayText(value(record, price)), right);
        }
        doc.write(row, kYear, asIs(record, year), right);
        doc.write(row, kDepartment, asIs(record, department), rightWrap);
    }

    ++row;
    QXlsx::Format total = cellFormat(true);
    QXlsx::Format totalRight = total;
    totalRight.setHorizontalAlignment(QXlsx::Format::AlignRight);
    QXlsx::Format totalCentered = total;
    totalCentered.setHorizontalAlignment(QXlsx::Format::AlignHCenter);
    QXlsx::Format totalMoney = totalRight;
    totalMoney.setNumberFormat(QStringLiteral("0.00"));
    doc.write(row, kNumber, QString(), total);
    doc.write(row, kAuthor, QStringLiteral("Итого: %1 экз.").arg(count), total);
    doc.write(row, kInventory, QString(), total);
    doc.write(row, kQuantity, copiesTotal, totalCentered);
    doc.write(row, kPrice, sum, totalMoney);
    for (int c = kYear; c <= kLastColumn; ++c)
        doc.write(row, c, QString(), total);

    const double widths[] = {6, 45, 10, 8, 9, 6, 10};
    for (int c = 0; c < kLastColumn; ++c)
        doc.setColumnWidth(c + 1, widths[c]);

    // Шапка таблицы — на каждой печатной странице.
    doc.defineName(QStringLiteral("_xlnm.Print_Titles"),
                   QStringLiteral("'%1'!$%2:$%2").arg(sheetName()).arg(kHeaderRow), QString(), sheetName());

    // QXlsx не умеет печать по ширине и закрепление строк:
    // сохраняем во временный файл и дописываем это через OpenXLSX.
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        setError(error, QStringLiteral("Не удалось создать временную папку"));
        return false;
    }
    const QString draft = tmp.filePath(QStringLiteral("report.xlsx"));
    if (!doc.saveAs(draft)) {
        setError(error, QStringLiteral("Не удалось записать список"));
        return false;
    }
    io::XlsxWorkbook workbook;
    if (!workbook.open(draft, error)
        || !workbook.setReportLayout(sheetName(), kHeaderRow, QString(), error, /*landscape=*/false))
        return false;
    // Сохранение — через папку с латинским путём и QSaveFile, как у рабочих копий.
    if (!workbook.saveAs(path, error)) {
        if (error)
            *error = QStringLiteral("%1\n\nЕсли файл с таким именем открыт в Excel, закройте его.").arg(*error);
        return false;
    }
    return true;
}

} // namespace bh::core
