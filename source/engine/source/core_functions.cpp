#include "core_functions.hpp"
#include "language.hpp"

#include "../../extern/cjson/cJSON.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

using chimera::lang::tr;

namespace chimera::fn {

const char *typeName(Type t)
{
	switch (t)
	{
	case Int: return "int";
	case Number: return "number";
	case Bool: return "bool";
	case Text: return "text";
	case Bytes: return "bytes";
	default: return "nil";
	}
}

bool utf8(const std::string &s)
{
	const auto *p = reinterpret_cast<const unsigned char *>(s.data());
	const auto *end = p + s.size();
	while (p < end)
	{
		const unsigned char c = *p;
		int more = 0;
		uint32_t cp = 0;
		if (c < 0x80) { p++; continue; }
		if (c >= 0xC2 && c <= 0xDF) { more = 1; cp = c & 0x1F; }
		else if (c >= 0xE0 && c <= 0xEF) { more = 2; cp = c & 0x0F; }
		else if (c >= 0xF0 && c <= 0xF4) { more = 3; cp = c & 0x07; }
		else return false;
		if (end - p <= more) return false;
		for (int k = 1; k <= more; k++)
		{
			if ((p[k] & 0xC0) != 0x80) return false;
			cp = cp << 6 | (p[k] & 0x3F);
		}
		/* no longer form than needed, no surrogate, nothing past U+10FFFF */
		if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
		p += more + 1;
	}
	return true;
}

namespace {

const char *const kKeywords[] = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
	"local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};

bool luaName(const std::string &n)
{
	if (n.empty() || n.size() > kMaxName || (n[0] >= '0' && n[0] <= '9') || n.rfind("__", 0) == 0) return false;
	for (const char c : n)
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
	for (const char *k : kKeywords)
		if (n == k) return false;
	return true;
}

bool typeOf(const std::string &name, Type &out)
{
	for (const Type t : {Int, Number, Bool, Text, Bytes})
		if (name == typeName(t))
		{
			out = t;
			return true;
		}
	return false;
}

int hexDigit(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* an example's value as its argument's type: false when it cannot be */
bool exampleValue(const cJSON *j, Type type, Value &out)
{
	out = Value{};
	out.type = type;
	switch (type)
	{
	case Int:
		if (!cJSON_IsNumber(j) || j->valuedouble != std::floor(j->valuedouble) || std::fabs(j->valuedouble) > 9007199254740992.0) return false;
		out.i = static_cast<int64_t>(j->valuedouble);
		return true;
	case Number:
		if (!cJSON_IsNumber(j)) return false;
		out.d = j->valuedouble;
		return true;
	case Bool:
		if (!cJSON_IsBool(j)) return false;
		out.b = cJSON_IsTrue(j);
		return true;
	case Text:
		if (!cJSON_IsString(j)) return false;
		out.data = j->valuestring;
		return utf8(out.data);
	case Bytes:
	{
		/* written as hex pairs: "00ff" */
		if (!cJSON_IsString(j)) return false;
		const std::string hex = j->valuestring;
		if (hex.size() % 2 != 0) return false;
		for (size_t k = 0; k < hex.size(); k += 2)
		{
			const int hi = hexDigit(hex[k]), lo = hexDigit(hex[k + 1]);
			if (hi < 0 || lo < 0) return false;
			out.data += static_cast<char>(hi << 4 | lo);
		}
		return true;
	}
	default: return false;
	}
}

void put8(std::string &s, uint8_t v) { s += static_cast<char>(v); }
void put32(std::string &s, uint32_t v)
{
	for (int k = 0; k < 4; k++) put8(s, static_cast<uint8_t>(v >> (8 * k)));
}
void put64(std::string &s, uint64_t v)
{
	for (int k = 0; k < 8; k++) put8(s, static_cast<uint8_t>(v >> (8 * k)));
}
uint32_t get32(const uint8_t *p) { return uint32_t{ p[0] } | uint32_t{ p[1] } << 8 | uint32_t{ p[2] } << 16 | uint32_t{ p[3] } << 24; }
uint64_t get64(const uint8_t *p) { return uint64_t{ get32(p) } | uint64_t{ get32(p + 4) } << 32; }

void putValue(std::string &s, const Value &v)
{
	put8(s, v.type);
	switch (v.type)
	{
	case Int: put64(s, static_cast<uint64_t>(v.i)); break;
	case Number:
	{
		uint64_t bits = 0;
		std::memcpy(&bits, &v.d, sizeof bits);
		put64(s, bits);
		break;
	}
	case Bool: put8(s, v.b ? 1 : 0); break;
	case Text:
	case Bytes:
		put32(s, static_cast<uint32_t>(v.data.size()));
		s += v.data;
		break;
	default: break;
	}
}

/* one value of an answer at p; false when it is cut short or of no known type */
bool getValue(const uint8_t *&p, const uint8_t *end, Value &v)
{
	v = Value{};
	if (p >= end) return false;
	const uint8_t type = *p++;
	switch (type)
	{
	case Nil: v.type = Nil; return true;
	case Int:
	case Number:
	{
		if (end - p < 8) return false;
		const uint64_t bits = get64(p);
		p += 8;
		v.type = static_cast<Type>(type);
		if (type == Int) v.i = static_cast<int64_t>(bits);
		else std::memcpy(&v.d, &bits, sizeof v.d);
		return true;
	}
	case Bool:
		if (end - p < 1 || *p > 1) return false;
		v.type = Bool;
		v.b = *p++ != 0;
		return true;
	case Text:
	case Bytes:
	{
		if (end - p < 4) return false;
		const uint32_t n = get32(p);
		p += 4;
		if (static_cast<uint64_t>(end - p) < n) return false;
		v.type = static_cast<Type>(type);
		v.data.assign(reinterpret_cast<const char *>(p), n);
		p += n;
		return true;
	}
	default: return false;
	}
}

} // namespace

std::vector<Function> declared(const cJSON *config, std::vector<std::string> &problems)
{
	std::vector<Function> out;
	/* lines for the core's author, as a log is (the package tests and
	 * standard error): where in the declaration, and what is wrong there */
	auto log = [&](const std::string &where, const std::string &what) { problems.push_back(where + ": " + what); };
	const cJSON *list = config != nullptr ? cJSON_GetObjectItemCaseSensitive(config, "luaFunctions") : nullptr;
	if (list == nullptr) return out;
	if (!cJSON_IsArray(list))
	{
		log("luaFunctions", "is not a list");
		return out;
	}
	std::set<std::string> names;
	int index = 0;
	const cJSON *entry = nullptr;
	cJSON_ArrayForEach(entry, list)
	{
		const cJSON *name = cJSON_GetObjectItemCaseSensitive(entry, "name");
		const std::string label = cJSON_IsString(name) ? std::string(name->valuestring) : "luaFunctions[" + std::to_string(index) + "]";
		index++;
		const size_t before = problems.size();
		if (!cJSON_IsObject(entry))
		{
			log(label, "is not an object");
			continue;
		}
		Function f;
		if (!cJSON_IsString(name) || !luaName(name->valuestring))
			log(label, "has no name a script can call (letters, digits and _, not first a digit or __, no Lua keyword, at most 64)");
		else if (!names.insert(name->valuestring).second)
			log(label, "is declared twice");
		else
			f.name = name->valuestring;
		const cJSON *help = cJSON_GetObjectItemCaseSensitive(entry, "help");
		if (!cJSON_IsString(help) || help->valuestring[0] == '\0') log(label, "has no help (a key of the package's tables)");
		else f.help = help->valuestring;
		const cJSON *writes = cJSON_GetObjectItemCaseSensitive(entry, "writes");
		if (writes != nullptr && !cJSON_IsBool(writes)) log(label + ".writes", "is neither true nor false");
		f.writes = cJSON_IsTrue(writes);
		/* its arguments, then what it returns: each a type and a help, an argument a name */
		for (const char *part : {"args", "returns"})
		{
			const bool args = std::strcmp(part, "args") == 0;
			std::vector<Param> &into = args ? f.args : f.returns;
			const cJSON *items = cJSON_GetObjectItemCaseSensitive(entry, part);
			if (items == nullptr) continue;
			if (!cJSON_IsArray(items))
			{
				log(label + "." + part, "is not a list");
				continue;
			}
			if (static_cast<size_t>(cJSON_GetArraySize(items)) > kMaxValues) log(label + "." + part, "has more than 16");
			bool optionalBefore = false;
			int k = 0;
			const cJSON *item = nullptr;
			cJSON_ArrayForEach(item, items)
			{
				const std::string where = label + "." + part + "[" + std::to_string(k++) + "]";
				if (!cJSON_IsObject(item))
				{
					log(where, "is not an object");
					continue;
				}
				Param p;
				const cJSON *pname = cJSON_GetObjectItemCaseSensitive(item, "name");
				const cJSON *ptype = cJSON_GetObjectItemCaseSensitive(item, "type");
				const cJSON *phelp = cJSON_GetObjectItemCaseSensitive(item, "help");
				const cJSON *poptional = cJSON_GetObjectItemCaseSensitive(item, "optional");
				if (cJSON_IsString(pname) && pname->valuestring[0] != '\0') p.name = pname->valuestring;
				else if (args) log(where, "has no name");
				if (!cJSON_IsString(ptype) || !typeOf(ptype->valuestring, p.type))
					log(where, "is of no type Chimera knows (int, number, bool, text or bytes)");
				if (!cJSON_IsString(phelp) || phelp->valuestring[0] == '\0') log(where, "has no help (a key of the package's tables)");
				else p.help = phelp->valuestring;
				if (poptional != nullptr && !cJSON_IsBool(poptional)) log(where + ".optional", "is neither true nor false");
				p.optional = cJSON_IsTrue(poptional);
				if (args && optionalBefore && !p.optional) log(where, "is needed after one that may be left out: only the last ones may be");
				optionalBefore = optionalBefore || p.optional;
				into.push_back(std::move(p));
			}
		}
		/* the example: arguments of the declared types, those that may be left out left out or not */
		if (const cJSON *example = cJSON_GetObjectItemCaseSensitive(entry, "example"))
		{
			size_t needed = 0;
			for (const Param &p : f.args) needed += p.optional ? 0 : 1;
			const size_t given = cJSON_IsArray(example) ? static_cast<size_t>(cJSON_GetArraySize(example)) : 0;
			if (!cJSON_IsArray(example) || given < needed || given > f.args.size())
				log(label + ".example", "is not a list of its arguments");
			else
			{
				size_t k = 0;
				const cJSON *v = nullptr;
				cJSON_ArrayForEach(v, example)
				{
					Value value;
					if (!exampleValue(v, f.args[k].type, value))
						log(label + ".example[" + std::to_string(k) + "]", std::string("is not of type ") + typeName(f.args[k].type) +
							(f.args[k].type == Bytes ? " (bytes are written as hex pairs)" : ""));
					f.example.push_back(std::move(value));
					k++;
				}
				f.hasExample = true;
			}
		}
		if (problems.size() == before) out.push_back(std::move(f));
	}
	return out;
}

std::vector<Function> declared(const char *json, size_t len, std::vector<std::string> &problems)
{
	cJSON *root = json != nullptr ? cJSON_ParseWithLength(json, len) : nullptr;
	std::vector<Function> out = declared(root, problems);
	cJSON_Delete(root);
	return out;
}

bool request(const Function &f, const std::vector<Value> &given, std::string &out, std::string &why)
{
	size_t count = given.size();
	while (count > 0 && given[count - 1].type == Nil) count--;
	if (count > f.args.size())
	{
		why = tr("engine.fn_too_many", {f.name, std::to_string(f.args.size()), std::to_string(count)});
		return false;
	}
	out.clear();
	put8(out, kFormat);
	put8(out, static_cast<uint8_t>(f.name.size()));
	put8(out, static_cast<uint8_t>(f.name.size() >> 8));
	out += f.name;
	put8(out, static_cast<uint8_t>(count));
	for (size_t k = 0; k < f.args.size(); k++)
	{
		const Param &p = f.args[k];
		const Value nil;
		const Value &v = k < count ? given[k] : nil;
		const std::string place = std::to_string(k + 1);
		if (v.type == Nil)
		{
			if (!p.optional)
			{
				why = tr("engine.fn_missing_argument", {f.name, place, p.name, typeName(p.type)});
				return false;
			}
			if (k < count) putValue(out, v);
			continue;
		}
		Value made;
		made.type = p.type;
		bool fits = true;
		switch (p.type)
		{
		case Int:
			if (v.type == Int) made.i = v.i;
			else if (v.type == Number && std::isfinite(v.d) && v.d == std::floor(v.d) && v.d >= -9223372036854775808.0 && v.d < 9223372036854775808.0)
				made.i = static_cast<int64_t>(v.d);
			else fits = false;
			break;
		case Number:
			if (v.type == Number) made.d = v.d;
			else if (v.type == Int) made.d = static_cast<double>(v.i);
			else fits = false;
			break;
		case Bool:
			if (v.type == Bool) made.b = v.b;
			else fits = false;
			break;
		case Text:
		case Bytes:
			if (v.type == Text || v.type == Bytes) made.data = v.data;
			else fits = false;
			break;
		default: fits = false;
		}
		if (!fits)
		{
			why = tr("engine.fn_wrong_argument", {f.name, place, p.name, typeName(p.type), typeName(v.type)});
			return false;
		}
		if (p.type == Text && !utf8(made.data))
		{
			why = tr("engine.fn_not_text", {f.name, place, p.name});
			return false;
		}
		putValue(out, made);
		if (out.size() > kMaxRequest)
		{
			why = tr("engine.fn_too_big", {f.name, std::to_string(kMaxRequest)});
			return false;
		}
	}
	return true;
}

uint32_t answerLength(const uint8_t *data, size_t len) { return data != nullptr && len >= 4 ? get32(data) : 0; }

Outcome answer(const Function &f, const uint8_t *data, size_t len, std::vector<Value> &values, std::string &refusal)
{
	values.clear();
	refusal.clear();
	/* what is wrong with it is said on standard error, for the core's author */
	auto log = [&](const char *what) {
		std::fprintf(stderr, "chimera functions: the core's answer to %s %s\n", f.name.c_str(), what);
		values.clear();
		return Outcome::Malformed;
	};
	if (data == nullptr || len < 6 || get32(data) != len) return log("does not say its own length");
	const uint8_t status = data[4];
	const size_t count = data[5];
	const uint8_t *p = data + 6, *end = data + len;
	std::vector<Value> got;
	for (size_t k = 0; k < count; k++)
	{
		Value v;
		if (!getValue(p, end, v)) return log("has a value cut short or of no type Chimera knows");
		got.push_back(std::move(v));
	}
	if (p != end) return log("has bytes after its values");
	switch (status)
	{
	case 0: break;
	case 1:
		if (got.size() != 1 || got[0].type != Text) return log("refuses with no text");
		refusal = got[0].data;
		return Outcome::Refused;
	case 2: return count == 0 ? Outcome::Unreadable : log("is of a status with values");
	case 3: return count == 0 ? Outcome::NoSuchFunction : log("is of a status with values");
	case 4: return count == 0 ? Outcome::TooLarge : log("is of a status with values");
	default: return log("is of no status Chimera knows");
	}
	/* the values its declaration says, in its order: an optional one may be nil or left out */
	if (got.size() > f.returns.size()) return log("gives more values than its declaration returns");
	for (size_t k = 0; k < f.returns.size(); k++)
	{
		const Param &r = f.returns[k];
		if (k >= got.size() || got[k].type == Nil)
		{
			if (!r.optional) return log("leaves out a value its declaration always returns");
			values.push_back(Value{});
			continue;
		}
		if (got[k].type != r.type) return log("gives a value of another type than its declaration says");
		if (r.type == Text && !utf8(got[k].data)) return log("gives text that is not UTF-8");
		values.push_back(std::move(got[k]));
	}
	return Outcome::Values;
}

std::string describe(const std::vector<Function> &functions, std::string (*text)(const void *ctx, const std::string &key), const void *ctx)
{
	cJSON *list = cJSON_CreateArray();
	for (const Function &f : functions)
	{
		cJSON *o = cJSON_CreateObject();
		cJSON_AddStringToObject(o, "name", f.name.c_str());
		cJSON_AddStringToObject(o, "help", text(ctx, f.help).c_str());
		for (const char *part : {"args", "returns"})
		{
			cJSON *items = cJSON_AddArrayToObject(o, part);
			for (const Param &p : std::strcmp(part, "args") == 0 ? f.args : f.returns)
			{
				cJSON *item = cJSON_CreateObject();
				cJSON_AddStringToObject(item, "name", p.name.c_str());
				cJSON_AddStringToObject(item, "type", typeName(p.type));
				cJSON_AddStringToObject(item, "help", text(ctx, p.help).c_str());
				cJSON_AddBoolToObject(item, "optional", p.optional);
				cJSON_AddItemToArray(items, item);
			}
		}
		cJSON_AddBoolToObject(o, "writes", f.writes);
		/* the example's arguments as the declaration wrote them, bytes as hex pairs */
		if (f.hasExample)
		{
			cJSON *example = cJSON_AddArrayToObject(o, "example");
			for (const Value &v : f.example)
			{
				switch (v.type)
				{
				case Int: cJSON_AddItemToArray(example, cJSON_CreateNumber(static_cast<double>(v.i))); break;
				case Number: cJSON_AddItemToArray(example, cJSON_CreateNumber(v.d)); break;
				case Bool: cJSON_AddItemToArray(example, cJSON_CreateBool(v.b)); break;
				case Text: cJSON_AddItemToArray(example, cJSON_CreateString(v.data.c_str())); break;
				case Bytes:
				{
					static const char digits[] = "0123456789abcdef";
					std::string hex;
					for (const char c : v.data)
					{
						hex += digits[static_cast<uint8_t>(c) >> 4];
						hex += digits[static_cast<uint8_t>(c) & 15];
					}
					cJSON_AddItemToArray(example, cJSON_CreateString(hex.c_str()));
					break;
				}
				default: cJSON_AddItemToArray(example, cJSON_CreateNull()); break;
				}
			}
		}
		cJSON_AddItemToArray(list, o);
	}
	char *printed = cJSON_PrintUnformatted(list);
	std::string out = printed != nullptr ? printed : "[]";
	cJSON_free(printed);
	cJSON_Delete(list);
	return out;
}

} // namespace chimera::fn
