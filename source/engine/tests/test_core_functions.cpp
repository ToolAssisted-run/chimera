/* test_core_functions.cpp - a core's own Lua functions (issue 711): the
 * declaration as the engine reads it, a call made a request in the format
 * miniBox's guest kit reads (waterbox_functions.h), and every answer a core
 * can give, read against the declaration - a malformed one refused, never
 * believed. No core runs here: the answers are written by hand, as a core
 * would write them. Plain asserts, run by `meson test -C build/meson-linux`.
 */

#include "../source/core_functions.hpp"
#include "../source/language.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace chimera::fn;
using chimera::lang::tr;

static int failures = 0;
#define CHECK(c)                                                                  \
	do                                                                            \
	{                                                                             \
		if (!(c))                                                                 \
		{                                                                         \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static std::vector<Function> parse(const std::string &json)
{
	std::vector<std::string> problems;
	std::vector<Function> out = declared(json.data(), json.size(), problems);
	for (const std::string &p : problems) std::fprintf(stderr, "  problem: %s\n", p.c_str());
	return out;
}

static Value integer(int64_t v)
{
	Value x;
	x.type = Int;
	x.i = v;
	return x;
}
static Value number(double v)
{
	Value x;
	x.type = Number;
	x.d = v;
	return x;
}
static Value boolean(bool v)
{
	Value x;
	x.type = Bool;
	x.b = v;
	return x;
}
static Value string(Type t, const std::string &s)
{
	Value x;
	x.type = t;
	x.data = s;
	return x;
}

/* an answer, as a core writes it */
struct Answer
{
	std::string bytes;
	explicit Answer(uint8_t status) { bytes.assign(6, '\0'), bytes[4] = static_cast<char>(status); }
	Answer &raw(const std::string &s) { bytes += s; return *this; }
	Answer &u8(uint8_t v) { bytes += static_cast<char>(v); return *this; }
	Answer &u32(uint32_t v) { for (int k = 0; k < 4; k++) u8(static_cast<uint8_t>(v >> (8 * k))); return *this; }
	Answer &u64(uint64_t v) { for (int k = 0; k < 8; k++) u8(static_cast<uint8_t>(v >> (8 * k))); return *this; }
	Answer &integer(int64_t v) { bytes[5]++; return u8(Int).u64(static_cast<uint64_t>(v)); }
	Answer &text(const std::string &s) { bytes[5]++; return u8(Text).u32(static_cast<uint32_t>(s.size())).raw(s); }
	Answer &data(const std::string &s) { bytes[5]++; return u8(Bytes).u32(static_cast<uint32_t>(s.size())).raw(s); }
	Answer &nil() { bytes[5]++; return u8(Nil); }
	/* its length written into it, as the format says */
	std::string done() const
	{
		std::string out = bytes;
		const auto n = static_cast<uint32_t>(out.size());
		for (int k = 0; k < 4; k++) out[k] = static_cast<char>(n >> (8 * k));
		return out;
	}
};

static Outcome readAnswer(const Function &f, const std::string &answer, std::vector<Value> &values, std::string &refusal)
{
	return chimera::fn::answer(f, reinterpret_cast<const uint8_t *>(answer.data()), answer.size(), values, refusal);
}

int main()
{
	const std::vector<Function> fs = parse(R"({"luaFunctions": [
		{"name": "read_virtual", "help": "fn.read", "args": [{"name": "address", "type": "int", "help": "fn.a"},
			{"name": "length", "type": "int", "help": "fn.n"}, {"name": "process", "type": "int", "help": "fn.p", "optional": true}],
			"returns": [{"type": "bytes", "help": "fn.r"}, {"name": "where", "type": "text", "help": "fn.w", "optional": true}], "example": [4096, 16]},
		{"name": "mix", "help": "fn.mix", "writes": true, "args": [{"name": "n", "type": "number", "help": "h"},
			{"name": "on", "type": "bool", "help": "h"}, {"name": "label", "type": "text", "help": "h"}, {"name": "raw", "type": "bytes", "help": "h"}]},
		{"name": "nothing", "help": "fn.nothing"}]})");
	CHECK(fs.size() == 3);
	if (fs.size() != 3) return 1;
	const Function &rv = fs[0], &mix = fs[1], &nothing = fs[2];
	CHECK(rv.name == "read_virtual" && rv.help == "fn.read" && !rv.writes && rv.args.size() == 3 && rv.args[2].optional && rv.returns.size() == 2);
	CHECK(rv.hasExample && rv.example.size() == 2 && rv.example[0].type == Int && rv.example[0].i == 4096 && rv.example[1].i == 16);
	CHECK(mix.writes && !mix.hasExample && mix.args[0].type == Number && mix.args[1].type == Bool && mix.args[2].type == Text && mix.args[3].type == Bytes);
	CHECK(nothing.args.empty() && nothing.returns.empty());

	/* a function with a problem is left out, the others offered */
	{
		std::vector<std::string> problems;
		const std::string json = R"({"luaFunctions": [{"name": "good", "help": "h"}, {"name": "bad"}]})";
		const std::vector<Function> some = declared(json.data(), json.size(), problems);
		CHECK(some.size() == 1 && some[0].name == "good" && problems.size() == 1);
		const std::string none = R"({"coreName": "x"})";
		problems.clear();
		CHECK(declared(none.data(), none.size(), problems).empty() && problems.empty());
	}

	/* the request: the format, the name, the count, each value as its type */
	{
		std::string out, why;
		CHECK(request(rv, {integer(0x08000000), number(16.0)}, out, why));
		const std::string expected = std::string("\x01\x0c\x00", 3) + "read_virtual" + std::string("\x02", 1) + std::string("\x01", 1) +
			std::string("\x00\x00\x00\x08\x00\x00\x00\x00", 8) + std::string("\x01", 1) + std::string("\x10\x00\x00\x00\x00\x00\x00\x00", 8);
		CHECK(out == expected);
		/* a nil left at the end is an argument not given; one before a given one is a nil */
		CHECK(request(rv, {integer(1), integer(2), Value{}}, out, why) && static_cast<uint8_t>(out[3 + 12]) == 2);
		CHECK(request(rv, {integer(1), integer(2), integer(3)}, out, why) && static_cast<uint8_t>(out[3 + 12]) == 3);
		std::string mixed;
		CHECK(request(mix, {integer(3), boolean(true), string(Bytes, "h\xc3\xa9"), string(Text, std::string("\0\xff", 2))}, mixed, why));
		/* the whole number made a number, the string the text and the bytes declared */
		const size_t at = 3 + 3 + 1;
		CHECK(static_cast<uint8_t>(mixed[at]) == Number && static_cast<uint8_t>(mixed[at + 9]) == Bool && mixed[at + 10] == 1);
		CHECK(static_cast<uint8_t>(mixed[at + 11]) == Text && mixed.substr(at + 16, 3) == "h\xc3\xa9");
		CHECK(static_cast<uint8_t>(mixed[at + 19]) == Bytes && mixed.substr(at + 24, 2) == std::string("\0\xff", 2) && mixed.size() == at + 26);
		/* a number with no fraction is a whole number; one with a fraction is not */
		CHECK(request(rv, {number(4096.0), integer(1)}, out, why));
		CHECK(!request(rv, {number(1.5), integer(1)}, out, why) && why == tr("engine.fn_wrong_argument", {"read_virtual", "1", "address", "int", "number"}));
		/* refused: too many, one needed left out, a nil where one is needed, another type, text that is not UTF-8 */
		CHECK(!request(rv, {integer(1), integer(2), integer(3), integer(4)}, out, why) && why == tr("engine.fn_too_many", {"read_virtual", "3", "4"}));
		CHECK(!request(rv, {integer(1)}, out, why) && why == tr("engine.fn_missing_argument", {"read_virtual", "2", "length", "int"}));
		CHECK(!request(rv, {Value{}, integer(2)}, out, why) && why == tr("engine.fn_missing_argument", {"read_virtual", "1", "address", "int"}));
		CHECK(!request(mix, {integer(1), integer(1), string(Text, "a"), string(Bytes, "b")}, out, why) &&
			why == tr("engine.fn_wrong_argument", {"mix", "2", "on", "bool", "int"}));
		CHECK(!request(mix, {integer(1), boolean(false), string(Bytes, "\xff\xfe"), string(Bytes, "b")}, out, why) &&
			why == tr("engine.fn_not_text", {"mix", "3", "label"}));
		CHECK(!request(mix, {integer(1), boolean(false), string(Text, "a"), string(Bytes, std::string(kMaxRequest, 'x'))}, out, why) &&
			why == tr("engine.fn_too_big", {"mix", std::to_string(kMaxRequest)}));
		CHECK(request(nothing, {}, out, why) && out == std::string("\x01\x07\x00", 3) + "nothing" + std::string("\x00", 1));
	}

	/* the answers */
	{
		std::vector<Value> v;
		std::string refusal;
		CHECK(readAnswer(rv, Answer(0).data(std::string("\0\x01", 2)).text("FCRAM").done(), v, refusal) == Outcome::Values && v.size() == 2 &&
			v[0].type == Bytes && v[0].data == std::string("\0\x01", 2) && v[1].type == Text && v[1].data == "FCRAM");
		/* an optional value left out, or nil, is nil */
		CHECK(readAnswer(rv, Answer(0).data("ab").done(), v, refusal) == Outcome::Values && v.size() == 2 && v[1].type == Nil);
		CHECK(readAnswer(rv, Answer(0).data("ab").nil().done(), v, refusal) == Outcome::Values && v.size() == 2 && v[1].type == Nil);
		CHECK(readAnswer(nothing, Answer(0).done(), v, refusal) == Outcome::Values && v.empty());
		CHECK(readAnswer(rv, Answer(1).text("fn.unmapped\x1f" "4096").done(), v, refusal) == Outcome::Refused && refusal == "fn.unmapped\x1f" "4096");
		CHECK(readAnswer(rv, Answer(2).done(), v, refusal) == Outcome::Unreadable);
		CHECK(readAnswer(rv, Answer(3).done(), v, refusal) == Outcome::NoSuchFunction);
		CHECK(readAnswer(rv, Answer(4).done(), v, refusal) == Outcome::TooLarge);
		/* never believed when it is not what the format and the declaration say */
		CHECK(readAnswer(rv, Answer(0).done(), v, refusal) == Outcome::Malformed && v.empty());                         /* a value always returned left out */
		CHECK(readAnswer(rv, Answer(0).integer(5).done(), v, refusal) == Outcome::Malformed);                            /* of another type */
		CHECK(readAnswer(rv, Answer(0).data("a").text("b").integer(1).done(), v, refusal) == Outcome::Malformed);       /* more than declared */
		CHECK(readAnswer(rv, Answer(0).data("a").text("\xff").done(), v, refusal) == Outcome::Malformed);              /* text not UTF-8 */
		CHECK(readAnswer(rv, Answer(1).done(), v, refusal) == Outcome::Malformed);                                       /* a refusal with no key */
		CHECK(readAnswer(rv, Answer(9).done(), v, refusal) == Outcome::Malformed);                                       /* no status Chimera knows */
		CHECK(readAnswer(rv, Answer(3).integer(1).done(), v, refusal) == Outcome::Malformed);                            /* a status with values */
		std::string cut = Answer(0).data("abcdef").done();
		cut.resize(cut.size() - 2);
		cut[0] = static_cast<char>(cut.size());
		CHECK(readAnswer(rv, cut, v, refusal) == Outcome::Malformed);                                                    /* cut short */
		std::string extra = Answer(0).data("ab").raw("zz").done();
		CHECK(readAnswer(rv, extra, v, refusal) == Outcome::Malformed);                                                  /* bytes after its values */
		std::string unknown = Answer(0).u8(7).done();
		unknown[5] = 1;
		CHECK(readAnswer(rv, unknown, v, refusal) == Outcome::Malformed);                                                /* a value of no type */
		std::string lying = Answer(0).data("ab").done();
		lying[0] = 99;
		CHECK(readAnswer(rv, lying, v, refusal) == Outcome::Malformed);                                                  /* a length it does not have */
		CHECK(answerLength(reinterpret_cast<const uint8_t *>(lying.data()), lying.size()) == 99);
		CHECK(readAnswer(rv, std::string("\x05\0\0\0\0", 5), v, refusal) == Outcome::Malformed);                        /* shorter than a header */
	}

	/* UTF-8: what is, and what is not */
	CHECK(utf8("") && utf8("abc") && utf8("h\xc3\xa9") && utf8("\xe2\x82\xac") && utf8("\xf0\x9f\x98\x80"));
	CHECK(!utf8("\xff") && !utf8("\xc3") && !utf8("\xc0\x80") && !utf8("\xed\xa0\x80") && !utf8("\xf4\x90\x80\x80") && !utf8("\xe2\x82"));

	/* the list a script and an agent read: every help made the language's */
	{
		const std::string json = describe(fs, [](const void *, const std::string &key) { return "<" + key + ">"; }, nullptr);
		CHECK(json.find(R"("name":"read_virtual","help":"<fn.read>")") != std::string::npos);
		CHECK(json.find(R"({"name":"process","type":"int","help":"<fn.p>","optional":true})") != std::string::npos);
		CHECK(json.find(R"({"name":"where","type":"text","help":"<fn.w>","optional":true}],"writes":false,"example":[4096,16]})") != std::string::npos);
		CHECK(json.find(R"("name":"mix")") != std::string::npos && json.find(R"("writes":true})") != std::string::npos);
		CHECK(describe({}, [](const void *, const std::string &k) { return k; }, nullptr) == "[]");
	}

	if (failures == 0) std::printf("core functions: all checks passed\n");
	return failures == 0 ? 0 : 1;
}
