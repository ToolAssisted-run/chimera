/* TAStudio's piano roll with more columns than it has room for (issue 568):
 * a column that starts past the roll's edge is not seen, so it is not read,
 * nor asked of the scripts. The picture is the same as before: what a roll
 * wide enough for every column shows on the same width. And an analog
 * column is wide enough for its widest number, "-32768" with its minus sign
 * (issue 673). */
#include <QGuiApplication>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>

#include <cstdio>
#include <string>

#include "../piano_roll_item.hpp"
#include "../qml_view_model.hpp"
#include "chimera/vm/rows.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

/* frames of many buttons, every second one held, counting the cells read */
class Buttons : public chimera::vm::RowModel
{
public:
	explicit Buttons(int columns) : columns_(columns) {}
	int64_t rowCount() const override { return 1000; }
	int32_t columnCount() const override { return columns_; }
	std::string columnName(int32_t c) const override { return "B" + std::to_string(c); }
	chimera::vm::Value cell(int64_t row, int32_t c) const override
	{
		reads++;
		return (row + c) % 2 == 0;
	}
	int32_t columnPlayer(int32_t c) const override { return 1 + c / 8; }
	mutable int64_t reads = 0;

private:
	int columns_;
};

/* an analog control's column, of the range a core declares */
class Analog : public chimera::vm::RowModel
{
public:
	Analog(int64_t lo, int64_t hi) : lo_(lo), hi_(hi) {}
	int64_t rowCount() const override { return 10; }
	int32_t columnCount() const override { return 1; }
	std::string columnName(int32_t) const override { return "LSX"; }
	chimera::vm::Value cell(int64_t, int32_t) const override { return lo_; }
	bool columnIsNumber(int32_t) const override { return true; }
	std::pair<int64_t, int64_t> columnRange(int32_t) const override { return {lo_, hi_}; }

private:
	int64_t lo_, hi_;
};

int64_t asked = 0;

/* the roll drawn at a width, its picture and the cells read for it */
QImage paint(Buttons &model, int width, int height)
{
	chimera::qt::QmlRows rows(model, nullptr);
	chimera::qt::PianoRollItem roll;
	roll.setRows(&rows);
	roll.setProperty("queries", true);
	roll.setWidth(width);
	roll.setHeight(height);
	roll.setTopRow(10);
	QImage image(width, height, QImage::Format_RGB32);
	image.fill(Qt::black);
	QPainter p(&image);
	roll.paint(&p);
	return image;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	/* every question a script would be asked counted, none answered */
	chimera::qt::PianoRollItem::setQuery([](std::vector<chimera::qt::PianoRollItem::Asked> &a) { asked += static_cast<int64_t>(a.size()); });
	const int width = 400, height = 300;

	Buttons many(256);
	asked = 0;
	const QImage narrow = paint(many, width, height);
	const int64_t narrowReads = many.reads, narrowAsked = asked;
	many.reads = 0;
	asked = 0;
	const QImage wide = paint(many, 20000, height);
	const int64_t wideReads = many.reads, wideAsked = asked;
	std::printf("256 columns: %lld cells read and %lld questions on %d pixels, %lld and %lld with room for all\n",
		static_cast<long long>(narrowReads), static_cast<long long>(narrowAsked), width, static_cast<long long>(wideReads),
		static_cast<long long>(wideAsked));
	CHECK(narrowReads > 0 && narrowAsked > 0);
	CHECK(narrowReads * 8 < wideReads && narrowAsked * 8 < wideAsked);
	/* the same pixels as the wide roll's on the width shown */
	CHECK(narrow == wide.copy(0, 0, width, height));

	/* the columns past the edge are not read at all: 64 columns or 256, as many cells */
	Buttons fewer(64);
	asked = 0;
	const QImage fewerImage = paint(fewer, width, height);
	CHECK(fewer.reads == narrowReads && asked == narrowAsked);
	CHECK(fewerImage == narrow);

	/* an analog column fits its widest number, the minus sign too */
	{
		Analog wideRange(-32768, 32767), narrowRange(-128, 127);
		chimera::qt::QmlRows wideRows(wideRange, nullptr), narrowRows(narrowRange, nullptr);
		chimera::qt::PianoRollItem a, b;
		a.setRows(&wideRows);
		b.setRows(&narrowRows);
		/* the roll's own font, as it makes it */
		QFont font(QStringLiteral("Arial"));
		font.setPointSizeF(8.25);
		font.setBold(true);
		const QFontMetrics fm(font);
		std::printf("analog columns: %d pixels for -32768..32767 (\"-32768\" is %d), %d for -128..127\n", a.columnWidthOf(0),
			fm.horizontalAdvance(QStringLiteral("-32768")), b.columnWidthOf(0));
		/* (a pixel either way: the roll's font is measured where it is drawn) */
		CHECK(a.columnWidthOf(0) + 1 >= fm.horizontalAdvance(QStringLiteral("-32768")) + 6);
		CHECK(b.columnWidthOf(0) >= fm.horizontalAdvance(QStringLiteral("88888")) + 6);
		CHECK(a.columnWidthOf(0) > b.columnWidthOf(0));
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
