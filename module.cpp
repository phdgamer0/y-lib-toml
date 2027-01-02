// Toml for y--: a thin object layer over toml++ (parse, read, edit and write TOML).
// A Document owns the parsed tree; a Table or Array is a view that names its place by a path, so it stays valid
// (or raises KeyError) when the tree changes under it.
#include "ymmlib.hpp"
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <toml++/toml.hpp>
using namespace ymmlib;

namespace {

struct Seg {
	bool idx = false;
	std::string key;
	long long i = 0;
};
struct Ref {
	std::shared_ptr<toml::table> root;
	std::vector<Seg> path;
};

const int MAX_DEPTH = 200;

std::string pathText(const std::vector<Seg> &p) {
	std::string s;
	for (const auto &g : p) {
		if (g.idx)
			s += "[" + std::to_string(g.i) + "]";
		else
			s += (s.empty() ? "" : ".") + g.key;
	}
	return s;
}

// "a.b[2].\"c.d\"": keys separated by dots, a key in double quotes may hold dots, [n] picks an array element (negative: from the end)
std::vector<Seg> parsePath(const std::string &t, const std::string &fn, int l, int c) {
	std::vector<Seg> out;
	size_t p = 0;
	auto bad = [&](const std::string &why) { return ValueError(fn + ": bad path '" + t + "': " + why, l, c); };
	if (t.empty())
		return out;
	bool needKey = true;
	while (p < t.size()) {
		if (t[p] == '[') {
			size_t e = t.find(']', p);
			if (e == std::string::npos)
				throw bad("missing ]");
			std::string n = t.substr(p + 1, e - p - 1);
			char *end = nullptr;
			long long v = strtoll(n.c_str(), &end, 10);
			if (n.empty() || *end)
				throw bad("an index must be a number");
			Seg g;
			g.idx = true;
			g.i = v;
			out.push_back(g);
			p = e + 1;
			needKey = false;
			if (p < t.size() && t[p] == '.') {
				p++;
				needKey = true;
				if (p >= t.size())
					throw bad("ends with a dot");
			}
			continue;
		}
		Seg g;
		if (t[p] == '"') {
			p++;
			for (;; p++) {
				if (p >= t.size())
					throw bad("unterminated quote");
				if (t[p] == '\\' && p + 1 < t.size()) {
					g.key += t[++p];
					continue;
				}
				if (t[p] == '"')
					break;
				g.key += t[p];
			}
			p++;
		} else {
			while (p < t.size() && t[p] != '.' && t[p] != '[')
				g.key += t[p++];
			if (g.key.empty())
				throw bad("empty key");
		}
		out.push_back(g);
		needKey = false;
		if (p < t.size() && t[p] == '.') {
			p++;
			needKey = true;
			if (p >= t.size())
				throw bad("ends with a dot");
		} else if (p < t.size() && t[p] != '[')
			throw bad("expected . or [ after a key");
	}
	if (needKey)
		throw bad("ends with a dot");
	return out;
}

const char *kindOf(const toml::node *n) {
	if (!n)
		return "none";
	switch (n->type()) {
	case toml::node_type::table: return "table";
	case toml::node_type::array: return "array";
	case toml::node_type::string: return "string";
	case toml::node_type::integer: return "integer";
	case toml::node_type::floating_point: return "float";
	case toml::node_type::boolean: return "boolean";
	case toml::node_type::date: return "date";
	case toml::node_type::time: return "time";
	case toml::node_type::date_time: return "datetime";
	default: return "none";
	}
}

// one step down; null when the place does not exist
toml::node *step(toml::node *n, const Seg &g) {
	if (!n)
		return nullptr;
	if (g.idx) {
		auto *a = n->as_array();
		if (!a)
			return nullptr;
		long long i = g.i < 0 ? g.i + (long long)a->size() : g.i;
		return i < 0 || i >= (long long)a->size() ? nullptr : a->get((size_t)i);
	}
	auto *t = n->as_table();
	return t ? t->get(g.key) : nullptr;
}
toml::node *resolve(const Ref &r, const std::vector<Seg> &sub) {
	toml::node *n = r.root.get();
	for (const auto &g : r.path)
		n = step(n, g);
	for (const auto &g : sub)
		n = step(n, g);
	return n;
}
std::string fullPath(const Ref &r, const std::vector<Seg> &sub) {
	std::vector<Seg> all = r.path;
	all.insert(all.end(), sub.begin(), sub.end());
	return pathText(all);
}

template <class T> std::string show(const T &v) {
	std::ostringstream o;
	o << v;
	return o.str();
}

Value toValue(const toml::node &n) {
	switch (n.type()) {
	case toml::node_type::table: {
		ValueMap items;
		for (auto &&[k, v] : *n.as_table())
			items[Value::String(std::string(k.str()))] = toValue(v);
		return Value::Dict(items);
	}
	case toml::node_type::array: {
		std::vector<Value> out;
		for (auto &v : *n.as_array())
			out.push_back(toValue(v));
		return Value::List(out);
	}
	case toml::node_type::string: return Value::String(n.as_string()->get());
	case toml::node_type::integer: return Value::Int(n.as_integer()->get());
	case toml::node_type::floating_point: return Value::Float(n.as_floating_point()->get());
	case toml::node_type::boolean: return Value::Bool(n.as_boolean()->get());
	case toml::node_type::date: return Value::String(show(n.as_date()->get()));
	case toml::node_type::time: return Value::String(show(n.as_time()->get()));
	case toml::node_type::date_time: return Value::String(show(n.as_date_time()->get()));
	default: return Value::None();
	}
}

std::unique_ptr<toml::node> fromValue(const Value &v, const std::string &fn, int l, int c, int depth = 0) {
	if (depth > MAX_DEPTH)
		throw ValueError(fn + ": the value is nested too deep or contains itself", l, c);
	switch (v.type) {
	case ValueType::BOOL: return std::make_unique<toml::value<bool>>(v.asBool());
	case ValueType::INT: return std::make_unique<toml::value<int64_t>>((int64_t)v.asInt());
	case ValueType::FLOAT: return std::make_unique<toml::value<double>>(v.asFloat());
	case ValueType::STRING: return std::make_unique<toml::value<std::string>>(v.asString());
	case ValueType::LIST:
	case ValueType::TUPLE: {
		auto arr = std::make_unique<toml::array>();
		const auto &el = v.type == ValueType::LIST ? (const std::vector<Value> &)static_cast<ListObject *>(v.ref.get())->elements : static_cast<TupleObject *>(v.ref.get())->elements;
		for (const auto &e : el)
			arr->push_back(*fromValue(e, fn, l, c, depth + 1));
		return arr;
	}
	case ValueType::DICT: {
		auto t = std::make_unique<toml::table>();
		for (const auto &kv : static_cast<DictObject *>(v.ref.get())->items) {
			if (kv.first.type != ValueType::STRING)
				throw TypeError(fn + ": a TOML key must be a str, got " + typeOf(kv.first), l, c);
			t->insert_or_assign(kv.first.asString(), *fromValue(kv.second, fn, l, c, depth + 1));
		}
		return t;
	}
	case ValueType::NONE: throw ValueError(fn + ": TOML has no null; leave the key out", l, c);
	case ValueType::BIGINT: throw OverflowError(fn + ": the integer does not fit TOML's 64 bits", l, c);
	default: throw TypeError(fn + ": a " + typeOf(v) + " has no TOML form", l, c);
	}
}

// "2026-12-29", "13:05:09", "2026-12-29T13:05:09+03:00" as a node of that kind
std::unique_ptr<toml::node> dateFrom(const std::string &text, toml::node_type want, const std::string &fn, int l, int c) {
	const char *kind = want == toml::node_type::date ? "date" : want == toml::node_type::time ? "time" : "date-time";
	toml::table t;
	try {
		t = toml::parse("v = " + text);
	} catch (const toml::parse_error &) {
		throw ValueError(fn + ": '" + text + "' is not a TOML " + kind, l, c);
	}
	toml::node *n = t.get("v");
	if (!n || n->type() != want)
		throw ValueError(fn + ": '" + text + "' is not a TOML " + kind, l, c);
	if (want == toml::node_type::date)
		return std::make_unique<toml::value<toml::date>>(n->as_date()->get());
	if (want == toml::node_type::time)
		return std::make_unique<toml::value<toml::time>>(n->as_time()->get());
	return std::make_unique<toml::value<toml::date_time>>(n->as_date_time()->get());
}

[[noreturn]] void parseFail(const toml::parse_error &e, const std::string &fn, int l, int c) {
	const auto &b = e.source().begin;
	std::string where = e.source().path ? *e.source().path + ":" : "";
	throw ValueError(fn + ": " + where + "line " + std::to_string(b.line) + ", column " + std::to_string(b.column) + ": " + std::string(e.description()), l, c);
}

std::shared_ptr<toml::table> parseText(const std::string &text, const std::string &name, const std::string &fn, int l, int c) {
	try {
		return std::make_shared<toml::table>(name.empty() ? toml::parse(text) : toml::parse(text, name));
	} catch (const toml::parse_error &e) {
		parseFail(e, fn, l, c);
	}
}

Class *gDoc, *gTable, *gArray;

// ---- operations shared by Table (path text) and Array (an index) ----
using Sub = std::vector<Seg>;

toml::node &need(const Ref &r, const Sub &s, const std::string &fn, int l, int c) {
	toml::node *n = resolve(r, s);
	if (!n)
		throw KeyError(fn + ": no value at '" + fullPath(r, s) + "'", l, c);
	return *n;
}

Value viewOf(const Ref &r, const Sub &s, bool wantTable, const std::string &fn, int l, int c) {
	toml::node &n = need(r, s, fn, l, c);
	if (wantTable ? !n.is_table() : !n.is_array())
		throw TypeError(fn + ": '" + fullPath(r, s) + "' is a " + kindOf(&n) + ", not " + (wantTable ? "a table" : "an array"), l, c);
	auto *nr = new Ref{r.root, r.path};
	nr->path.insert(nr->path.end(), s.begin(), s.end());
	return (wantTable ? gTable : gArray)->make(nr);
}

// the typed getters: kind of node wanted, how to read it, the default's type
struct Getter {
	const char *name, *ret, *kind, *doc;
};
const Getter GETTERS[] = {
	{"get_str", "str", "string", "the string"},
	{"get_int", "int", "integer", "the integer"},
	{"get_float", "float", "float", "the float (an integer is converted)"},
	{"get_bool", "bool", "boolean", "the boolean"},
	{"get_date", "str", "date", "the date as 'YYYY-MM-DD'"},
	{"get_time", "str", "time", "the time as 'HH:MM:SS' (fractions when present)"},
	{"get_datetime", "str", "datetime", "the date-time as ISO text ('2026-12-29T13:05:09+03:00', 'Z' for UTC, no offset for a local one)"},
};

Value typedGet(const Getter &g, const Ref &r, const Sub &s, const Args &a, const std::string &fn) {
	toml::node *n = resolve(r, s);
	if (!n) {
		if (a.has(1))
			return a.v(1);
		throw KeyError(fn + ": no value at '" + fullPath(r, s) + "'", a.line, a.col);
	}
	std::string want = g.kind, have = kindOf(n);
	if (have != want && !(want == "float" && have == "integer"))
		throw TypeError(fn + ": '" + fullPath(r, s) + "' is " + (have == "integer" || have == "array" ? "an " : "a ") + have + ", not " + (want == "integer" || want == "array" ? "an " : "a ") + want, a.line, a.col);
	if (want == "float" && have == "integer")
		return Value::Float((double)n->as_integer()->get());
	return toValue(*n);
}

// assign at the place sub names below the view: missing tables on the way are made; an array index must exist (or be one past the end)
void assignAt(const Ref &r, Sub sub, std::unique_ptr<toml::node> val, const std::string &fn, int l, int c) {
	std::vector<Seg> all = r.path;
	all.insert(all.end(), sub.begin(), sub.end());
	if (all.empty())
		throw ValueError(fn + ": cannot replace the whole document; set a key", l, c);
	toml::node *n = r.root.get();
	for (size_t k = 0; k + 1 < all.size(); k++) {
		const Seg &g = all[k];
		toml::node *nx = step(n, g);
		if (!nx) {
			if (g.idx || !n->is_table())
				throw KeyError(fn + ": no value at '" + pathText(std::vector<Seg>(all.begin(), all.begin() + (long)k + 1)) + "'", l, c);
			if (all[k + 1].idx)
				throw KeyError(fn + ": no array at '" + pathText(std::vector<Seg>(all.begin(), all.begin() + (long)k + 1)) + "'", l, c);
			nx = &n->as_table()->insert_or_assign(g.key, toml::table{}).first->second;
		}
		n = nx;
	}
	const Seg &last = all.back();
	if (last.idx) {
		auto *arr = n->as_array();
		if (!arr)
			throw TypeError(fn + ": '" + pathText(std::vector<Seg>(all.begin(), all.end() - 1)) + "' is a " + kindOf(n) + ", not an array", l, c);
		long long i = last.i < 0 ? last.i + (long long)arr->size() : last.i;
		if (i < 0 || i > (long long)arr->size())
			throw IndexError(fn + ": index " + std::to_string(last.i) + " is outside the array of " + std::to_string(arr->size()), l, c);
		if (i == (long long)arr->size())
			arr->push_back(*val);
		else
			arr->replace(arr->begin() + i, *val);
	} else {
		auto *t = n->as_table();
		if (!t)
			throw TypeError(fn + ": '" + pathText(std::vector<Seg>(all.begin(), all.end() - 1)) + "' is a " + kindOf(n) + ", not a table", l, c);
		t->insert_or_assign(last.key, *val);
	}
}

toml::array &arrayAt(const Ref &r, const Sub &s, const std::string &fn, int l, int c) {
	toml::node &n = need(r, s, fn, l, c);
	if (!n.is_array())
		throw TypeError(fn + ": '" + fullPath(r, s) + "' is a " + kindOf(&n) + ", not an array", l, c);
	return *n.as_array();
}

Sub keySub(const Args &a, size_t i, const std::string &fn) { return parsePath(a.s(i), fn, a.line, a.col); }
Sub idxSub(long long i) {
	Seg g;
	g.idx = true;
	g.i = i;
	return {g};
}

std::string formatNode(const toml::node &n, int how) {
	std::ostringstream o;
	if (how == 0)
		o << toml::toml_formatter{n};
	else
		o << toml::json_formatter{n};
	return o.str();
}

bool readFile(const std::string &path, std::string &out) {
	std::ifstream f(path, std::ios::binary);
	if (!f)
		return false;
	std::ostringstream o;
	o << f.rdbuf();
	out = o.str();
	return true;
}

// methods that both views have; `arr` picks the argument (an index or a path) and the receiver's kind
void common(Class &C, bool arr, const char *what) {
	std::string pn = arr ? "index" : "path";
	std::string pt = arr ? "int" : "str";
	std::string w = what;
	auto subOf = [arr](const Args &a, const std::string &fn) { return arr ? idxSub(a.i(0)) : keySub(a, 0, fn); };
	std::string P = std::string("Toml.") + (arr ? "Array." : "Table.");
	C.method("has", {{pn, pt}}, "bool", arr ? "True when the index exists." : "True when a value exists at the path.", [=](Args &a) {
		return Value::Bool(resolve(*a.handle<Ref>(), subOf(a, P + "has")) != nullptr);
	});
	C.method("kind", {{pn, pt}}, "str", "What is there: 'table', 'array', 'string', 'integer', 'float', 'boolean', 'date', 'time', 'datetime' or 'none' (nothing).", [=](Args &a) {
		return Value::String(kindOf(resolve(*a.handle<Ref>(), subOf(a, P + "kind"))));
	});
	C.method("get", {{pn, pt}, {"fallback?", "json"}}, "json", "The value as plain data (dict, list, str, int, float, bool; dates and times as ISO text). Raises KeyError when it is missing and no default is given.", [=](Args &a) {
		auto s = subOf(a, P + "get");
		toml::node *n = resolve(*a.handle<Ref>(), s);
		if (!n) {
			if (a.has(1))
				return a.v(1);
			throw KeyError(P + "get: no value at '" + fullPath(*a.handle<Ref>(), s) + "'", a.line, a.col);
		}
		return toValue(*n);
	});
	for (const Getter &g : GETTERS) {
		std::string t = g.ret;
		C.method(g.name, {{pn, pt}, {"fallback?", t}}, t, std::string("Read ") + g.doc + ". A missing value gives the default, or raises KeyError without one; a value of another kind raises TypeError.", [=, &g](Args &a) {
			return typedGet(g, *a.handle<Ref>(), subOf(a, P + g.name), a, P + g.name);
		});
	}
	C.method("table", {{pn, pt}}, "Table", "A view of the table there. Raises KeyError or TypeError.", [=](Args &a) {
		return viewOf(*a.handle<Ref>(), subOf(a, P + "table"), true, P + "table", a.line, a.col);
	});
	C.method("array", {{pn, pt}}, "Array", "A view of the array there. Raises KeyError or TypeError.", [=](Args &a) {
		return viewOf(*a.handle<Ref>(), subOf(a, P + "array"), false, P + "array", a.line, a.col);
	});
	C.method("set", {{pn, pt}, {"value", "json"}}, "None", std::string("Put a value there: a dict becomes a table, a list an array. Tables on the way are made. ") + (arr ? "The index may be the array's size (append)." : "A path like 'a.b[0].c' works; arrays must exist.") + " None is refused: TOML has no null.", [=](Args &a) {
		std::string fn = P + "set";
		assignAt(*a.handle<Ref>(), subOf(a, fn), fromValue(a.v(1), fn, a.line, a.col), fn, a.line, a.col);
		return Value::None();
	});
	struct D { const char *name; toml::node_type t; const char *doc; };
	static const D dates[] = {{"set_date", toml::node_type::date, "a date 'YYYY-MM-DD'"}, {"set_time", toml::node_type::time, "a time 'HH:MM:SS[.fff]'"}, {"set_datetime", toml::node_type::date_time, "a date-time '2026-12-29T13:05:09+03:00' (offset or Z optional)"}};
	for (const D &d : dates) {
		C.method(d.name, {{pn, pt}, {"text", "str"}}, "None", std::string("Put ") + d.doc + " there. Raises ValueError when the text is not of that kind.", [=, &d](Args &a) {
			std::string fn = P + d.name;
			assignAt(*a.handle<Ref>(), subOf(a, fn), dateFrom(a.s(1), d.t, fn, a.line, a.col), fn, a.line, a.col);
			return Value::None();
		});
	}
	C.method("remove", {{pn, pt}}, "bool", "Remove the value there; false when there was none.", [=](Args &a) {
		Ref &r = *a.handle<Ref>();
		Sub s = subOf(a, P + "remove");
		if (s.empty())
			return Value::Bool(false);
		Sub parent(s.begin(), s.end() - 1);
		toml::node *n = resolve(r, parent);
		if (!n)
			return Value::Bool(false);
		const Seg &g = s.back();
		if (g.idx) {
			auto *ar = n->as_array();
			if (!ar)
				return Value::Bool(false);
			long long i = g.i < 0 ? g.i + (long long)ar->size() : g.i;
			if (i < 0 || i >= (long long)ar->size())
				return Value::Bool(false);
			ar->erase(ar->begin() + i);
			return Value::Bool(true);
		}
		auto *t = n->as_table();
		return Value::Bool(t && t->erase(g.key) > 0);
	});
	C.method("line", {{pn, pt}}, "int", "The line in the parsed text where the value starts; 0 for a value made by the program.", [=](Args &a) {
		toml::node &n = need(*a.handle<Ref>(), subOf(a, P + "line"), P + "line", a.line, a.col);
		return Value::Int((long long)n.source().begin.line);
	});
	C.method("column", {{pn, pt}}, "int", "The column in the parsed text where the value starts; 0 for a value made by the program.", [=](Args &a) {
		toml::node &n = need(*a.handle<Ref>(), subOf(a, P + "column"), P + "column", a.line, a.col);
		return Value::Int((long long)n.source().begin.column);
	});
	// the node this view stands for
	auto self = [](Args &a, const std::string &fn) -> toml::node & { return need(*a.handle<Ref>(), {}, fn, a.line, a.col); };
	C.method("to_string", {}, "str", std::string("This ") + w + " as TOML text.", [=](Args &a) { return Value::String(formatNode(self(a, P + "to_string"), 0)); });
	C.method("to_json_text", {}, "str", std::string("This ") + w + " as JSON text (dates and times become strings).", [=](Args &a) { return Value::String(formatNode(self(a, P + "to_json_text"), 1)); });
	C.method(arr ? "to_list" : "to_dict", {}, "json", std::string("This ") + w + " as plain data.", [=](Args &a) { return toValue(self(a, P + "to_dict")); });
	C.method("size", {}, "int", arr ? "The number of elements." : "The number of keys.", [=](Args &a) {
		toml::node &n = self(a, P + "size");
		return Value::Int(arr ? (long long)n.as_array()->size() : (long long)n.as_table()->size());
	});
}

} // namespace

extern "C" void YlangLoadModule(std::shared_ptr<Env> env, const std::vector<std::string> &symbols) {
	Module m(env, symbols, "Toml", "TOML documents on toml++: parse, read with types, edit and write.");
	m.version("0.1.1");
	auto release = [](void *p) { delete static_cast<Ref *>(p); };

	Class &T = m.cls("Table", "A view of a table inside a document. Paths are keys separated by dots, with [n] for array elements: 'server.ports[0]', '\"a.b\".c'. The view stays valid when the document changes; it raises KeyError when its table is gone.");
	T.resource(release);
	T.ctor({}, "A Table comes from Document.table(path) or Table.table(path).", [](Args &a) -> void * { throw TypeError("Toml.Table: use Document.table(path)", a.line, a.col); });
	common(T, false, "table");
	T.method("keys", {{"path?", "str"}}, "list[str]", "The keys of the table at the path (this table when no path), in sorted order.", [](Args &a) {
		Ref &r = *a.handle<Ref>();
		Sub s = a.has(0) ? keySub(a, 0, "Toml.Table.keys") : Sub{};
		toml::node &n = need(r, s, "Toml.Table.keys", a.line, a.col);
		if (!n.is_table())
			throw TypeError("Toml.Table.keys: '" + fullPath(r, s) + "' is a " + kindOf(&n) + ", not a table", a.line, a.col);
		std::vector<Value> out;
		for (auto &&[k, v] : *n.as_table()) {
			(void)v;
			out.push_back(Value::String(std::string(k.str())));
		}
		return Value::List(out);
	});
	T.method("append", {{"path", "str"}, {"value", "json"}}, "None", "Add a value to the end of the array at the path.", [](Args &a) {
		toml::array &arr = arrayAt(*a.handle<Ref>(), keySub(a, 0, "Toml.Table.append"), "Toml.Table.append", a.line, a.col);
		arr.push_back(*fromValue(a.v(1), "Toml.Table.append", a.line, a.col));
		return Value::None();
	});

	Class &D = m.cls("Document", "A parsed TOML document. It is a Table (the root) with parse and save on top.");
	D.inherits(T);
	D.ctor({{"data?", "dict[str, json]"}}, "An empty document, or one made from a dict (nested dicts become tables).", [](Args &a) -> void * {
		auto root = std::make_shared<toml::table>();
		if (a.has(0)) {
			auto n = fromValue(a.v(0), "Toml.Document", a.line, a.col);
			*root = std::move(*n->as_table());
		}
		return new Ref{root, {}};
	});
	D.method("save", {{"path", "str"}}, "None", "Write the document as TOML text to a file (replaced). Raises IOError when it cannot be written.", [](Args &a) {
		Ref &r = *a.handle<Ref>();
		std::ofstream f(a.s(0), std::ios::binary | std::ios::trunc);
		if (!f)
			throw IOError("Toml.Document.save: cannot write '" + a.s(0) + "'", a.line, a.col);
		f << toml::toml_formatter{*r.root};
		f.close();
		if (!f)
			throw IOError("Toml.Document.save: write to '" + a.s(0) + "' failed", a.line, a.col);
		return Value::None();
	});

	Class &A = m.cls("Array", "A view of an array inside a document; elements are addressed by index (negative counts from the end).");
	A.resource(release);
	A.ctor({}, "An Array comes from Document.array(path) or Table.array(path).", [](Args &a) -> void * { throw TypeError("Toml.Array: use Document.array(path)", a.line, a.col); });
	common(A, true, "array");
	A.method("push", {{"value", "json"}}, "None", "Add a value at the end.", [](Args &a) {
		arrayAt(*a.handle<Ref>(), {}, "Toml.Array.push", a.line, a.col).push_back(*fromValue(a.v(0), "Toml.Array.push", a.line, a.col));
		return Value::None();
	});
	struct PD { const char *name; toml::node_type t; };
	static const PD pds[] = {{"push_date", toml::node_type::date}, {"push_time", toml::node_type::time}, {"push_datetime", toml::node_type::date_time}};
	for (const PD &d : pds)
		A.method(d.name, {{"text", "str"}}, "None", "Add a date, time or date-time at the end (ISO text).", [&d](Args &a) {
			std::string fn = std::string("Toml.Array.") + d.name;
			arrayAt(*a.handle<Ref>(), {}, fn, a.line, a.col).push_back(*dateFrom(a.s(0), d.t, fn, a.line, a.col));
			return Value::None();
		});
	A.method("insert", {{"index", "int"}, {"value", "json"}}, "None", "Insert a value before the index (the size appends).", [](Args &a) {
		toml::array &arr = arrayAt(*a.handle<Ref>(), {}, "Toml.Array.insert", a.line, a.col);
		long long i = a.i(0) < 0 ? a.i(0) + (long long)arr.size() : a.i(0);
		if (i < 0 || i > (long long)arr.size())
			throw IndexError("Toml.Array.insert: index " + std::to_string(a.i(0)) + " is outside the array of " + std::to_string(arr.size()), a.line, a.col);
		arr.insert(arr.begin() + i, *fromValue(a.v(1), "Toml.Array.insert", a.line, a.col));
		return Value::None();
	});
	A.method("clear", {}, "None", "Remove every element.", [](Args &a) {
		arrayAt(*a.handle<Ref>(), {}, "Toml.Array.clear", a.line, a.col).clear();
		return Value::None();
	});

	gDoc = &D;
	gTable = &T;
	gArray = &A;

	m.fn("parse", {{"text", "str"}}, "Document", "Parse TOML text. Raises ValueError with the line and column of a mistake.", [](Args &a) {
		return gDoc->make(new Ref{parseText(a.s(0), "", "Toml.parse", a.line, a.col), {}});
	});
	m.fn("parse_file", {{"path", "str"}}, "Document", "Read and parse a TOML file. Raises FileNotFoundError, or ValueError with path, line and column.", [](Args &a) {
		std::string text;
		struct stat st;
		if (stat(a.s(0).c_str(), &st) != 0 || (st.st_mode & S_IFMT) == S_IFDIR)
			throw FileNotFoundError("Toml.parse_file: cannot open '" + a.s(0) + "'", a.line, a.col);
		if (!readFile(a.s(0), text))
			throw IOError("Toml.parse_file: cannot read '" + a.s(0) + "'", a.line, a.col);
		return gDoc->make(new Ref{parseText(text, a.s(0), "Toml.parse_file", a.line, a.col), {}});
	});
	m.fn("loads", {{"text", "str"}}, "json", "Parse TOML text straight to plain data (a dict).", [](Args &a) {
		return toValue(*parseText(a.s(0), "", "Toml.loads", a.line, a.col));
	});
	m.fn("dumps", {{"data", "dict[str, json]"}}, "str", "TOML text of a dict (nested dicts become tables, lists arrays). Raises ValueError for None, TypeError for a key that is not a str.", [](Args &a) {
		auto n = fromValue(a.v(0), "Toml.dumps", a.line, a.col);
		return Value::String(formatNode(*n, 0));
	});
	m.fn("check", {{"text", "str"}}, "json", "None when the text is valid TOML; else a dict with 'message', 'line' and 'column' of the first mistake.", [](Args &a) {
		try {
			(void)toml::parse(a.s(0));
		} catch (const toml::parse_error &e) {
			ValueMap d;
			d[Value::String("message")] = Value::String(std::string(e.description()));
			d[Value::String("line")] = Value::Int((long long)e.source().begin.line);
			d[Value::String("column")] = Value::Int((long long)e.source().begin.column);
			return Value::Dict(d);
		}
		return Value::None();
	});
	m.fn("version", {}, "str", "The version of toml++ this library was built with.", [](Args &) {
		return Value::String(std::to_string(TOML_LIB_MAJOR) + "." + std::to_string(TOML_LIB_MINOR) + "." + std::to_string(TOML_LIB_PATCH));
	});
	m.finish();
}
