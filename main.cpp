// EUID: kp1225
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using std::string;
using Tokens = std::vector<string>;

enum class Type { Str, Hash, List };

// One stored value. Hash fields use a linear-scanned pair list.
struct Value {
    Type type = Type::Str;
    string str;
    std::vector<std::pair<string, string>> hash;
    std::vector<string> list;
    long long expireAt = 0;  // absolute unix seconds, 0 = never
};

// Custom chained hash table: key -> Value.
class Index {
public:
    Index() : buckets_(64) {}

    Value* find(const string& key) {
        for (auto& e : buckets_[slot(key)])
            if (e.first == key) return &e.second;
        return nullptr;
    }

    // Insert or replace; last write wins.
    Value& put(const string& key, const Value& v) {
        Value* cur = find(key);
        if (cur) {
            *cur = v;
            return *cur;
        }
        if (size_ >= buckets_.size() * 2) grow();
        auto& b = buckets_[slot(key)];
        b.emplace_back(key, v);
        ++size_;
        return b.back().second;
    }

    bool erase(const string& key) {
        auto& b = buckets_[slot(key)];
        for (size_t i = 0; i < b.size(); ++i) {
            if (b[i].first == key) {
                b.erase(b.begin() + static_cast<long>(i));
                --size_;
                return true;
            }
        }
        return false;
    }

    std::vector<string> keys() const {
        std::vector<string> out;
        for (const auto& b : buckets_)
            for (const auto& e : b) out.push_back(e.first);
        return out;
    }

    void clear() {
        buckets_.assign(64, {});
        size_ = 0;
    }

private:
    using Bucket = std::vector<std::pair<string, Value>>;
    std::vector<Bucket> buckets_;
    size_t size_ = 0;

    static size_t hash(const string& s) {  // FNV-1a
        size_t h = 1469598103934665603ULL;
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        return h;
    }
    size_t slot(const string& k) const { return hash(k) % buckets_.size(); }

    void grow() {
        std::vector<Bucket> old;
        old.swap(buckets_);
        buckets_.assign(old.size() * 2, {});
        for (auto& b : old)
            for (auto& e : b) buckets_[slot(e.first)].push_back(e);
    }
};

static long long nowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Log encoding: each token is "_" + text with space/%/newline escaped.
static string encodeToken(const string& s) {
    static const char* hex = "0123456789ABCDEF";
    string out = "_";
    for (unsigned char c : s) {
        if (c == ' ' || c == '%' || c == '\n' || c == '\r') {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

static string decodeToken(const string& s) {
    string out;
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

static bool parseInt(const string& s, long long& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtoll(s.c_str(), &end, 10);
    return *end == '\0';
}

class Database {
public:
    explicit Database(const string& path) : path_(path) {
        replay();
        log_.open(path_, std::ios::app);
    }

    string execute(const Tokens& t, bool replaying = false) {
        const string& c = t[0];
        size_t n = t.size();

        if (c == "SET") {
            if (n != 3) return "ERROR";
            Value v;
            v.str = t[2];
            idx_.put(t[1], v);
            record(t, replaying);
            return "OK";
        }
        if (c == "GET") {
            if (n != 2) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "";  // missing key -> empty response
            return v->type == Type::Str ? v->str : "ERROR";
        }
        if (c == "DEL") {
            if (n != 2) return "ERROR";
            bool had = live(t[1]) != nullptr;
            idx_.erase(t[1]);
            if (had) record(t, replaying);
            return had ? "1" : "0";
        }
        if (c == "EXISTS") {
            if (n != 2) return "ERROR";
            return live(t[1]) ? "1" : "0";
        }
        if (c == "MSET") {
            if (n < 3 || n % 2 == 0) return "ERROR";
            for (size_t i = 1; i < n; i += 2) {
                Value v;
                v.str = t[i + 1];
                idx_.put(t[i], v);
            }
            record(t, replaying);
            return "OK";
        }
        if (c == "MGET") {
            if (n < 2) return "ERROR";
            string out;
            for (size_t i = 1; i < n; ++i) {
                Value* v = live(t[i]);
                if (i > 1) out += '\n';
                out += (v && v->type == Type::Str) ? v->str : "(nil)";
            }
            return out;
        }
        if (c == "EXPIRE") {
            long long secs;
            if (n != 3 || !parseInt(t[2], secs)) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "0";
            v->expireAt = nowSec() + secs;
            record({"EXPIREAT", t[1], std::to_string(v->expireAt)}, replaying);
            return "1";
        }
        if (c == "EXPIREAT") {  // internal: absolute form used by the log
            long long at;
            if (n != 3 || !parseInt(t[2], at)) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "0";
            v->expireAt = at;
            return "1";
        }
        if (c == "TTL") {
            if (n != 2) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "-2";
            if (v->expireAt == 0) return "-1";
            return std::to_string(v->expireAt - nowSec());
        }
        if (c == "RANGE") {
            if (n != 3) return "ERROR";
            const string lo = (t[1] == "\"\"") ? "" : t[1];
            const string hi = (t[2] == "\"\"") ? "" : t[2];
            std::vector<string> out;
            for (const auto& k : idx_.keys())
                 if (k >= lo && (hi.empty() || k <= hi) && live(k)) out.push_back(k);
           
            std::sort(out.begin(), out.end());
            string res;
            for (const auto& k : out) res += k + "\n";
            return res + "END";  // keys, then END marker
        }
        if (c == "HSET") {
            if (n != 4) return "ERROR";
            Value* v = live(t[1]);
            if (!v) {
                Value nv;
                nv.type = Type::Hash;
                v = &idx_.put(t[1], nv);
            }
            if (v->type != Type::Hash) return "ERROR";
            record(t, replaying);
            for (auto& f : v->hash) {
                if (f.first == t[2]) {
                    f.second = t[3];
                    return "0";
                }
            }
            v->hash.emplace_back(t[2], t[3]);
            return "1";
        }
        if (c == "HGET") {
            if (n != 3) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "(nil)";
            if (v->type != Type::Hash) return "ERROR";
            for (const auto& f : v->hash)
                if (f.first == t[2]) return f.second;
            return "(nil)";
        }
        if (c == "HGETALL") {
            if (n != 2) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "(empty)";
            if (v->type != Type::Hash) return "ERROR";
            std::vector<string> out;
            for (const auto& f : v->hash) {
                out.push_back(f.first);
                out.push_back(f.second);
            }
            return join(out);
        }
        if (c == "LPUSH" || c == "RPUSH") {
            if (n != 3) return "ERROR";
            Value* v = live(t[1]);
            if (!v) {
                Value nv;
                nv.type = Type::List;
                v = &idx_.put(t[1], nv);
            }
            if (v->type != Type::List) return "ERROR";
            if (c == "LPUSH")
                v->list.insert(v->list.begin(), t[2]);
            else
                v->list.push_back(t[2]);
            record(t, replaying);
            return std::to_string(v->list.size());
        }
        if (c == "LRANGE") {
            long long a, b;
            if (n != 4 || !parseInt(t[2], a) || !parseInt(t[3], b)) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "(empty)";
            if (v->type != Type::List) return "ERROR";
            long long len = static_cast<long long>(v->list.size());
            if (a < 0) a += len;
            if (b < 0) b += len;
            a = std::max(a, 0LL);
            b = std::min(b, len - 1);
            std::vector<string> out;
            for (long long i = a; i <= b; ++i) out.push_back(v->list[static_cast<size_t>(i)]);
            return join(out);
        }
        if (c == "LPOP" || c == "RPOP") {
            if (n != 2) return "ERROR";
            Value* v = live(t[1]);
            if (!v) return "";
            if (v->type != Type::List) return "ERROR";
            if (v->list.empty()) return "";
            string item;
            if (c == "LPOP") {
                item = v->list.front();
                v->list.erase(v->list.begin());
            } else {
                item = v->list.back();
                v->list.pop_back();
            }
            record(t, replaying);
            return item;
        }
        if (c == "INCR" || c == "DECR") {
            if (n != 2) return "ERROR";
            Value* v = live(t[1]);
            long long cur = 0;
            if (v) {
                if (v->type != Type::Str || !parseInt(v->str, cur)) return "ERROR";
            } else {
                v = &idx_.put(t[1], Value());
            }
            cur += (c == "INCR") ? 1 : -1;
            v->str = std::to_string(cur);
            record(t, replaying);
            return v->str;
        }
        if (c == "FLUSHDB") {
            idx_.clear();
            record(t, replaying);
            return "OK";
        }
        if (c == "BEGIN") {
            if (inTx_) return "ERROR";
            snapshot_ = idx_;
            inTx_ = true;
            return "OK";
        }
        if (c == "COMMIT") {
            if (!inTx_) return "ERROR";
            for (const auto& line : pending_) writeLine(line);
            pending_.clear();
            inTx_ = false;
            return "OK";
        }
        if (c == "ABORT") {
            if (!inTx_) return "ERROR";
            idx_ = snapshot_;
            pending_.clear();
            inTx_ = false;
            return "OK";
        }
        return "ERROR";
    }

private:
    string path_;
    std::ofstream log_;
    Index idx_;
    Index snapshot_;
    bool inTx_ = false;
    std::vector<string> pending_;

    static string join(const std::vector<string>& v) {
        if (v.empty()) return "(empty)";
        string out;
        for (size_t i = 0; i < v.size(); ++i) {
            if (i) out += '\n';
            out += v[i];
        }
        return out;
    }

    // Lookup that lazily removes expired keys.
    Value* live(const string& key) {
        Value* v = idx_.find(key);
        if (v && v->expireAt != 0 && v->expireAt <= nowSec()) {
            idx_.erase(key);
            return nullptr;
        }
        return v;
    }

    void writeLine(const string& line) {
        log_ << line << '\n';
        log_.flush();  // persist immediately
    }

    // Append a mutation to the log (buffered while in a transaction).
    void record(const Tokens& t, bool replaying) {
        if (replaying) return;
        string line;
        for (size_t i = 0; i < t.size(); ++i) {
            if (i) line += ' ';
            line += encodeToken(t[i]);
        }
        if (inTx_)
            pending_.push_back(line);
        else
            writeLine(line);
    }

    // Rebuild state by replaying the log.
    void replay() {
        std::ifstream in(path_);
        string line;
        while (std::getline(in, line)) {
            Tokens t;
            size_t pos = 0;
            while (pos < line.size()) {
                size_t sp = line.find(' ', pos);
                if (sp == string::npos) sp = line.size();
                string raw = line.substr(pos, sp - pos);
                if (!raw.empty()) t.push_back(decodeToken(raw));
                pos = sp + 1;
            }
            if (!t.empty()) execute(t, true);
        }
    }
};

// Index of the token where "rest of line" values begin (so values can hold spaces).
static size_t restStart(const string& cmd) {
    if (cmd == "SET" || cmd == "LPUSH" || cmd == "RPUSH") return 2;
    if (cmd == "HSET") return 3;
    return static_cast<size_t>(-1);
}

static Tokens parseLine(const string& line) {
    Tokens t;
    size_t pos = 0;
    const size_t n = line.size();
    while (true) {
        while (pos < n && (line[pos] == ' ' || line[pos] == '\t' || line[pos] == '\r')) ++pos;
        if (pos >= n) break;
        if (!t.empty() && t.size() == restStart(t[0])) {
            size_t end = n;
            while (end > pos && (line[end - 1] == ' ' || line[end - 1] == '\r')) --end;
            t.push_back(line.substr(pos, end - pos));
            break;
        }
        size_t end = pos;
        while (end < n && line[end] != ' ' && line[end] != '\t' && line[end] != '\r') ++end;
        string tok = line.substr(pos, end - pos);
        if (t.empty()) std::transform(tok.begin(), tok.end(), tok.begin(), ::toupper);
        t.push_back(tok);
        pos = end;
    }
    return t;
}

int main() {
    Database db("data.db");
    string line;
    while (std::getline(std::cin, line)) {
        Tokens t = parseLine(line);
        if (t.empty()) continue;
        if (t[0] == "EXIT") break;
        std::cout << db.execute(t) << std::endl;  // endl flushes for piped testers
    }
    return 0;
}