#pragma once
/* A core's own Lua functions (issue 711, user-decided 2026-12-02): what a
 * package declares under "luaFunctions" in waterbox.config, and the requests
 * and answers that carry a call between the engine and the core (miniBox's
 * guest kit, waterbox_functions.h, is the core's side; its comment has the
 * format). Nothing here knows any function: a call is checked against its
 * declaration, and an answer against it too, and that is all. */

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct cJSON;

namespace chimera::fn {

/* the types of values, as they are written */
enum Type : uint8_t
{
	Nil = 0,
	Int = 1,
	Number = 2,
	Bool = 3,
	Text = 4,
	Bytes = 5,
};

constexpr uint8_t kFormat = 1;
/* the most arguments, and values returned, of one call */
constexpr size_t kMaxValues = 16;
/* the longest name */
constexpr size_t kMaxName = 64;
/* the most bytes a request, and an answer, may have */
constexpr uint64_t kMaxRequest = uint64_t{ 1 } << 20;
constexpr uint64_t kMaxAnswer = uint64_t{ 16 } << 20;

struct Value
{
	Type type = Nil;
	int64_t i = 0;
	double d = 0;
	bool b = false;
	std::string data;   /* Text (UTF-8) or Bytes */
};

struct Param
{
	std::string name, help;
	Type type = Nil;
	bool optional = false;
};

struct Function
{
	std::string name, help;
	std::vector<Param> args, returns;
	/* it changes the machine: its calls are machine changes, as a memory write is */
	bool writes = false;
	/* arguments a checker may call it with (chimera-run --check-functions) */
	bool hasExample = false;
	std::vector<Value> example;
};

/* "int", "number", "bool", "text", "bytes", "nil" */
const char *typeName(Type t);
/* whether the bytes are UTF-8 */
bool utf8(const std::string &s);

/* The functions waterbox.config declares that can be offered, and a line for
 * each thing that keeps one out (for the core's author: the package tests
 * list them, and a session says them on standard error). A package with no
 * "luaFunctions" declares none and has no problem. */
std::vector<Function> declared(const cJSON *config, std::vector<std::string> &problems);
std::vector<Function> declared(const char *json, size_t len, std::vector<std::string> &problems);

/* The arguments a script gave, made what the declaration says (a whole
 * number given as 3.0 is 3; a string is the text or the bytes declared; a
 * nil left at the end is an argument not given), written as a request for
 * the core. False with `why`, in the language in use. */
bool request(const Function &f, const std::vector<Value> &given, std::string &out, std::string &why);

/* What the core answered */
enum class Outcome
{
	Values,          /* `values`, as the declaration says: one for each return, nil for an optional one left out */
	Refused,         /* `refusal`: a key of the package's tables, its arguments after 0x1F */
	Unreadable,      /* the core could not read the request (another format) */
	NoSuchFunction,  /* the core does not have the function it declares */
	TooLarge,        /* the answer did not fit the core's buffer */
	Malformed,       /* an answer that is not what the format or the declaration says (said on standard error) */
};
Outcome answer(const Function &f, const uint8_t *data, size_t len, std::vector<Value> &values, std::string &refusal);

/* The whole length an answer says it has: its first four bytes, or 0 */
uint32_t answerLength(const uint8_t *data, size_t len);

/* A list of the declaration as JSON: name, help (each key given to
 * `text`, which makes it the language in use), args and returns (name,
 * type, help, optional), writes, and the example's arguments where there
 * is one (bytes as hex pairs, as declared) */
std::string describe(const std::vector<Function> &functions, std::string (*text)(const void *ctx, const std::string &key), const void *ctx);

} // namespace chimera::fn
