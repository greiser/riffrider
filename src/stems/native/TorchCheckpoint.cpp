#include "stems/native/TorchCheckpoint.h"

#include <wx/string.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <variant>

namespace rm::sep {

// Number of elements; -1 when a dimension is negative or the product does not fit (a damaged file).
int64_t TorchTensor::numel() const
{
    int64_t n = 1;
    for (int64_t d : shape) {
        if (d < 0) return -1;
        if (d != 0 && n > INT64_MAX / d) return -1;
        n *= d;
    }
    return n;
}

namespace {

// ---------------------------------------------------------------------------------------------
// A tiny, inert pickle VM: builds values, never executes anything.
// ---------------------------------------------------------------------------------------------
struct Value;
using ValuePtr = std::shared_ptr<Value>;

struct Value {
    enum class Kind { None, Bool, Int, Float, Str, Bytes, Tuple, List, Dict, Global, Storage, Tensor, Opaque, Mark };
    Kind kind = Kind::None;
    int64_t i = 0;
    double f = 0;
    std::string s, s2;                                   // Str / Global(module, name) / Storage(dtype, key)
    std::vector<ValuePtr> items;                         // Tuple / List
    std::vector<std::pair<ValuePtr, ValuePtr>> dict;     // Dict (insertion order)
    TorchTensor tensor;

    static ValuePtr Make(Kind k) { auto v = std::make_shared<Value>(); v->kind = k; return v; }
};

std::string DtypeFromStorage(const std::string& name)
{
    if (name == "FloatStorage") return "float32";
    if (name == "HalfStorage") return "float16";
    if (name == "BFloat16Storage") return "bfloat16";
    if (name == "DoubleStorage") return "float64";
    if (name == "LongStorage") return "int64";
    if (name == "IntStorage") return "int32";
    if (name == "BoolStorage") return "bool";
    return "unknown:" + name;
}

class Unpickler {
public:
    Unpickler(const uint8_t* p, size_t n) : m_p(p), m_end(p + n) {}

    ValuePtr run(std::string& err)
    {
        try {
            for (;;) {
                const uint8_t op = u8();
                switch (op) {
                case 0x80: u8(); break;                                     // PROTO
                case 0x95: skip(8); break;                                  // FRAME
                case '.': if (m_stack.empty()) throw std::runtime_error("empty stack at STOP"); return m_stack.back();
                case '(': push(Value::Make(Value::Kind::Mark)); break;      // MARK
                case 'N': push(Value::Make(Value::Kind::None)); break;
                case 0x88: case 0x89: { auto v = Value::Make(Value::Kind::Bool); v->i = op == 0x88; push(v); break; }
                case 'J': { auto v = Value::Make(Value::Kind::Int); v->i = int32_t(le(4)); push(v); break; }
                case 'K': { auto v = Value::Make(Value::Kind::Int); v->i = u8(); push(v); break; }
                case 'M': { auto v = Value::Make(Value::Kind::Int); v->i = int64_t(le(2)); push(v); break; }
                case 0x8a: {                                                 // LONG1
                    const int n = u8();
                    uint64_t x = 0;
                    for (int k = 0; k < n; ++k) x |= uint64_t(u8()) << (8 * k);
                    if (n > 0 && n < 8 && (x >> (8 * n - 1)) & 1) x |= ~uint64_t(0) << (8 * n);   // sign extend
                    auto v = Value::Make(Value::Kind::Int); v->i = int64_t(x); push(v); break;
                }
                case 'G': {                                                  // BINFLOAT (big endian)
                    uint64_t x = 0;
                    for (int k = 0; k < 8; ++k) x = (x << 8) | u8();
                    auto v = Value::Make(Value::Kind::Float); std::memcpy(&v->f, &x, 8); push(v); break;
                }
                case 'X': pushStr(size_t(le(4))); break;                      // BINUNICODE
                case 0x8c: pushStr(u8()); break;                              // SHORT_BINUNICODE
                case 0x8d: pushStr(size_t(le(8))); break;                     // BINUNICODE8
                case 'T': pushStr(size_t(le(4))); break;                      // BINSTRING
                case 'U': pushStr(u8()); break;                               // SHORT_BINSTRING
                case 'B': pushBytes(size_t(le(4))); break;                    // BINBYTES
                case 'C': pushBytes(u8()); break;                             // SHORT_BINBYTES
                case 0x8e: pushBytes(size_t(le(8))); break;                   // BINBYTES8
                case ')': push(Value::Make(Value::Kind::Tuple)); break;      // EMPTY_TUPLE
                case ']': push(Value::Make(Value::Kind::List)); break;       // EMPTY_LIST
                case '}': push(Value::Make(Value::Kind::Dict)); break;       // EMPTY_DICT
                case 't': { auto v = Value::Make(Value::Kind::Tuple); v->items = popMark(); push(v); break; }
                case 'l': { auto v = Value::Make(Value::Kind::List); v->items = popMark(); push(v); break; }
                case 0x85: case 0x86: case 0x87: {                           // TUPLE1..3
                    const int n = op - 0x84;
                    auto v = Value::Make(Value::Kind::Tuple);
                    v->items.resize(size_t(n));
                    for (int k = n - 1; k >= 0; --k) v->items[size_t(k)] = pop();
                    push(v); break;
                }
                case 'a': { auto x = pop(); top()->items.push_back(x); break; }                 // APPEND
                case 'e': { auto xs = popMark(); auto& l = top()->items; l.insert(l.end(), xs.begin(), xs.end()); break; }
                case 's': { auto v = pop(); auto k = pop(); top()->dict.emplace_back(k, v); break; }   // SETITEM
                case 'u': {                                                  // SETITEMS
                    auto xs = popMark();
                    auto d = top();
                    for (size_t k = 0; k + 1 < xs.size(); k += 2) d->dict.emplace_back(xs[k], xs[k + 1]);
                    break;
                }
                case 'd': { auto xs = popMark(); auto d = Value::Make(Value::Kind::Dict);
                            for (size_t k = 0; k + 1 < xs.size(); k += 2) d->dict.emplace_back(xs[k], xs[k + 1]);
                            push(d); break; }
                case 'c': {                                                  // GLOBAL "module\nname\n"
                    auto v = Value::Make(Value::Kind::Global);
                    v->s = line(); v->s2 = line(); push(v); break;
                }
                case 0x93: {                                                 // STACK_GLOBAL
                    auto name = pop(); auto mod = pop();
                    auto v = Value::Make(Value::Kind::Global); v->s = mod->s; v->s2 = name->s; push(v); break;
                }
                case 'q': memo(u8()); break;                                 // BINPUT
                case 'r': memo(uint32_t(le(4))); break;                      // LONG_BINPUT
                case 0x94: memo(uint32_t(m_memo.size())); break;             // MEMOIZE
                case 'h': push(get(u8())); break;                            // BINGET
                case 'j': push(get(uint32_t(le(4)))); break;                 // LONG_BINGET
                case 'Q': {                                                  // BINPERSID
                    auto pid = pop();
                    if (pid->kind != Value::Kind::Tuple || pid->items.size() < 5)
                        throw std::runtime_error("unexpected persistent id");
                    auto v = Value::Make(Value::Kind::Storage);
                    v->s = DtypeFromStorage(pid->items[1]->s2);
                    v->s2 = pid->items[2]->s;
                    v->i = pid->items[4]->i;
                    push(v); break;
                }
                case 'R': {                                                  // REDUCE
                    auto args = pop(); auto fn = pop();
                    push(reduce(fn, args)); break;
                }
                case 0x81: { auto args = pop(); auto cls = pop(); push(reduce(cls, args)); break; }   // NEWOBJ
                case 'b': pop(); break;                                      // BUILD: ignore state
                case '0': pop(); break;                                      // POP
                case '1': popMark(); break;                                  // POP_MARK
                case '2': push(top()); break;                                // DUP
                default: {
                    char buf[64];
                    std::snprintf(buf, sizeof buf, "unsupported pickle opcode 0x%02X", op);
                    throw std::runtime_error(buf);
                }
                }
            }
        } catch (const std::exception& e) {
            err = e.what();
            return nullptr;
        }
    }

private:
    ValuePtr reduce(const ValuePtr& fn, const ValuePtr& args)
    {
        const std::string name = fn->kind == Value::Kind::Global ? fn->s + "." + fn->s2 : std::string();
        auto arg = [&](size_t k) -> ValuePtr {
            if (args->kind != Value::Kind::Tuple || k >= args->items.size()) throw std::runtime_error("bad args for " + name);
            return args->items[k];
        };
        auto ints = [](const ValuePtr& t) {
            std::vector<int64_t> v;
            for (auto& x : t->items) v.push_back(x->i);
            return v;
        };
        if (name == "torch._utils._rebuild_tensor_v2" || name == "torch._utils._rebuild_tensor") {
            auto st = arg(0);
            if (st->kind != Value::Kind::Storage) throw std::runtime_error("tensor without storage");
            auto v = Value::Make(Value::Kind::Tensor);
            v->tensor.dtype = st->s;
            v->tensor.storageKey = st->s2;
            v->tensor.storageOffset = arg(1)->i;
            v->tensor.shape = ints(arg(2));
            v->tensor.stride = ints(arg(3));
            return v;
        }
        if (name == "torch._utils._rebuild_parameter" || name == "torch._utils._rebuild_parameter_with_state")
            return arg(0);
        if (name == "collections.OrderedDict" || name == "builtins.dict") return Value::Make(Value::Kind::Dict);
        return Value::Make(Value::Kind::Opaque);
    }

    uint8_t u8()
    {
        if (m_p >= m_end) throw std::runtime_error("truncated pickle");
        return *m_p++;
    }
    uint64_t le(int n)
    {
        uint64_t x = 0;
        for (int k = 0; k < n; ++k) x |= uint64_t(u8()) << (8 * k);
        return x;
    }
    void skip(size_t n) { if (size_t(m_end - m_p) < n) throw std::runtime_error("truncated pickle"); m_p += n; }
    std::string line()
    {
        std::string s;
        for (char c; (c = char(u8())) != '\n';) s += c;
        return s;
    }
    void pushStr(size_t n)
    {
        if (size_t(m_end - m_p) < n) throw std::runtime_error("truncated pickle");
        auto v = Value::Make(Value::Kind::Str);
        v->s.assign(reinterpret_cast<const char*>(m_p), n);
        m_p += n;
        push(v);
    }
    void pushBytes(size_t n) { pushStr(n); m_stack.back()->kind = Value::Kind::Bytes; }
    void push(ValuePtr v) { m_stack.push_back(std::move(v)); }
    ValuePtr pop()
    {
        if (m_stack.empty()) throw std::runtime_error("pickle stack underflow");
        auto v = m_stack.back();
        m_stack.pop_back();
        return v;
    }
    ValuePtr top()
    {
        if (m_stack.empty()) throw std::runtime_error("pickle stack underflow");
        return m_stack.back();
    }
    std::vector<ValuePtr> popMark()
    {
        std::vector<ValuePtr> v;
        while (!m_stack.empty() && m_stack.back()->kind != Value::Kind::Mark) { v.push_back(m_stack.back()); m_stack.pop_back(); }
        if (m_stack.empty()) throw std::runtime_error("MARK not found");
        m_stack.pop_back();
        return {v.rbegin(), v.rend()};
    }
    void memo(uint32_t k)
    {
        // A pickle numbers its memo entries 0, 1, 2 ...: an index far past the data's own size is a damaged file.
        if (k > kMaxMemo) throw std::runtime_error("pickle memo index too large");
        if (m_memo.size() <= k) m_memo.resize(size_t(k) + 1);
        m_memo[k] = top();
    }
    ValuePtr get(uint32_t k)
    {
        if (k >= m_memo.size() || !m_memo[k]) throw std::runtime_error("bad memo index");
        return m_memo[k];
    }

    static constexpr uint32_t kMaxMemo = 1u << 24;
    const uint8_t* m_p;
    const uint8_t* m_end;
    std::vector<ValuePtr> m_stack, m_memo;
};

// depth: a state dict nests a few levels; a dict that holds itself (possible through the memo) must not recurse
// without end.
void Flatten(const ValuePtr& d, const std::string& prefix, std::map<std::string, TorchTensor>& out, int depth = 0)
{
    if (depth > 16) return;
    for (auto& [k, v] : d->dict) {
        if (!k || !v || k->kind != Value::Kind::Str) continue;
        const std::string name = prefix.empty() ? k->s : prefix + "." + k->s;
        if (v->kind == Value::Kind::Tensor) out[name] = v->tensor;
        else if (v->kind == Value::Kind::Dict) Flatten(v, name, out, depth + 1);
    }
}

float HalfToFloat(uint16_t h)
{
    const uint32_t s = uint32_t(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
    uint32_t bits;
    if (e == 0) {
        if (m == 0) bits = s;
        else {   // subnormal
            int ee = -1;
            uint32_t mm = m;
            do { ++ee; mm <<= 1; } while (!(mm & 1024));
            bits = s | uint32_t(127 - 15 - ee) << 23 | (mm & 1023) << 13;
        }
    } else if (e == 31) bits = s | 0x7F800000u | m << 13;
    else bits = s | (e + 112) << 23 | m << 13;
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

} // namespace

// ---------------------------------------------------------------------------------------------

TorchCheckpoint::~TorchCheckpoint()
{
    if (m_f) std::fclose(m_f);
}

bool TorchCheckpoint::readAt(uint64_t off, void* dst, size_t n)
{
#ifdef _WIN32
    if (_fseeki64(m_f, int64_t(off), SEEK_SET) != 0) return false;
#else
    if (fseeko(m_f, off_t(off), SEEK_SET) != 0) return false;
#endif
    return std::fread(dst, 1, n, m_f) == n;
}

bool TorchCheckpoint::open(const std::string& pathUtf8)
{
#ifdef _WIN32
    m_f = _wfopen(wxString::FromUTF8(pathUtf8).wc_str(), L"rb");
#else
    m_f = std::fopen(pathUtf8.c_str(), "rb");
#endif
    if (!m_f) { m_error = "cannot open " + pathUtf8; return false; }
#ifdef _WIN32
    _fseeki64(m_f, 0, SEEK_END);
    m_fileSize = uint64_t(_ftelli64(m_f));
#else
    fseeko(m_f, 0, SEEK_END);
    m_fileSize = uint64_t(ftello(m_f));
#endif
    if (!readZipDirectory()) return false;

    std::string pkl;
    for (auto& [name, e] : m_entries) {
        if (name.size() >= 8 && name.compare(name.size() - 8, 8, "data.pkl") == 0) { pkl = name; break; }
    }
    if (pkl.empty()) { m_error = "not a PyTorch zip checkpoint (no data.pkl)"; return false; }
    m_prefix = pkl.substr(0, pkl.size() - 8);
    uint64_t off = 0, size = 0;
    if (!entryData(pkl, off, size) || size > (512u << 20)) { m_error = "cannot read data.pkl"; return false; }
    std::vector<uint8_t> buf(static_cast<size_t>(size));
    if (!readAt(off, buf.data(), buf.size())) { m_error = "cannot read data.pkl"; return false; }
    Unpickler up(buf.data(), buf.size());
    std::string err;
    ValuePtr root = up.run(err);
    if (!root) { m_error = "checkpoint pickle: " + err; return false; }
    if (root->kind != Value::Kind::Dict) { m_error = "checkpoint is not a dict"; return false; }
    ValuePtr sd = root;
    for (auto& [k, v] : root->dict)
        if (k->kind == Value::Kind::Str && (k->s == "state_dict" || k->s == "state" || k->s == "model") &&
            v->kind == Value::Kind::Dict) { sd = v; break; }
    Flatten(sd, "", m_tensors);
    if (m_tensors.empty()) { m_error = "no tensors found in checkpoint"; return false; }
    return true;
}

bool TorchCheckpoint::readZipDirectory()
{
    // End of central directory: last 22..(22+65535) bytes.
    const uint64_t tail = std::min<uint64_t>(m_fileSize, 22 + 65535 + 20);
    std::vector<uint8_t> t(static_cast<size_t>(tail));
    if (!readAt(m_fileSize - tail, t.data(), t.size())) { m_error = "cannot read zip trailer"; return false; }
    auto rd16 = [](const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; };
    auto rd32 = [](const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; };
    auto rd64 = [&](const uint8_t* p) { return uint64_t(rd32(p)) | uint64_t(rd32(p + 4)) << 32; };
    int64_t eocd = -1;
    for (int64_t i = int64_t(t.size()) - 22; i >= 0; --i)
        if (rd32(&t[size_t(i)]) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { m_error = "not a zip file (PyTorch checkpoints must use the zip format)"; return false; }
    uint64_t count = rd16(&t[size_t(eocd) + 10]);
    uint64_t cdSize = rd32(&t[size_t(eocd) + 12]);
    uint64_t cdOff = rd32(&t[size_t(eocd) + 16]);
    if (eocd >= 20 && rd32(&t[size_t(eocd) - 20]) == 0x07064b50) {    // ZIP64 locator
        const uint64_t z64 = rd64(&t[size_t(eocd) - 20 + 8]);
        uint8_t z[56];
        if (!readAt(z64, z, sizeof z) || rd32(z) != 0x06064b50) { m_error = "bad zip64 directory"; return false; }
        count = rd64(z + 32);
        cdSize = rd64(z + 40);
        cdOff = rd64(z + 48);
    }
    if (cdSize > (256u << 20)) { m_error = "zip directory too large"; return false; }
    std::vector<uint8_t> cd(static_cast<size_t>(cdSize));
    if (!readAt(cdOff, cd.data(), cd.size())) { m_error = "cannot read zip directory"; return false; }
    size_t p = 0;
    for (uint64_t k = 0; k < count; ++k) {
        if (p + 46 > cd.size() || rd32(&cd[p]) != 0x02014b50) { m_error = "corrupt zip directory"; return false; }
        Entry e;
        e.method = uint16_t(rd16(&cd[p + 10]));
        uint64_t csize = rd32(&cd[p + 20]);
        uint64_t usize = rd32(&cd[p + 24]);
        const size_t nlen = rd16(&cd[p + 28]), xlen = rd16(&cd[p + 30]), clen = rd16(&cd[p + 32]);
        uint64_t lho = rd32(&cd[p + 42]);
        if (p + 46 + nlen + xlen + clen > cd.size()) { m_error = "corrupt zip directory"; return false; }
        std::string name(reinterpret_cast<const char*>(&cd[p + 46]), nlen);
        // ZIP64 extra field
        size_t x = p + 46 + nlen;
        const size_t xe = x + xlen;
        while (x + 4 <= xe) {
            const uint32_t id = rd16(&cd[x]), sz = rd16(&cd[x + 2]);
            if (x + 4 + sz > xe) break;   // a field that claims to reach past the extra data: stop reading it
            size_t q = x + 4;
            if (id == 1) {
                if (usize == 0xFFFFFFFFu && q + 8 <= x + 4 + sz) { usize = rd64(&cd[q]); q += 8; }
                if (csize == 0xFFFFFFFFu && q + 8 <= x + 4 + sz) { csize = rd64(&cd[q]); q += 8; }
                if (lho == 0xFFFFFFFFu && q + 8 <= x + 4 + sz) { lho = rd64(&cd[q]); q += 8; }
            }
            x += 4 + sz;
        }
        e.offset = lho;
        e.size = csize;
        if (e.method != 0) e.size = csize;
        m_entries[name] = e;
        p += 46 + nlen + xlen + clen;
    }
    return true;
}

bool TorchCheckpoint::entryData(const std::string& name, uint64_t& dataOffset, uint64_t& size)
{
    auto it = m_entries.find(name);
    if (it == m_entries.end()) return false;
    if (it->second.method != 0) { m_error = "compressed zip entry " + name + " (unsupported)"; return false; }
    uint8_t h[30];
    if (!readAt(it->second.offset, h, 30)) return false;
    if ((uint32_t(h[0]) | uint32_t(h[1]) << 8 | uint32_t(h[2]) << 16 | uint32_t(h[3]) << 24) != 0x04034b50) return false;
    const uint32_t nlen = uint32_t(h[26]) | uint32_t(h[27]) << 8, xlen = uint32_t(h[28]) | uint32_t(h[29]) << 8;
    dataOffset = it->second.offset + 30 + nlen + xlen;
    size = it->second.size;
    return dataOffset <= m_fileSize && size <= m_fileSize - dataOffset;   // (no sum: it could wrap)
}

bool TorchCheckpoint::readFloat32(const TorchTensor& t, std::vector<float>& out)
{
    size_t esz = 0;
    if (t.dtype == "float32") esz = 4;
    else if (t.dtype == "float16" || t.dtype == "bfloat16") esz = 2;
    else if (t.dtype == "float64") esz = 8;
    else { m_error = "unsupported tensor dtype " + t.dtype; return false; }
    uint64_t off = 0, size = 0;
    if (!entryData(m_prefix + "data/" + t.storageKey, off, size)) {
        m_error = "missing storage " + t.storageKey;
        return false;
    }
    const int64_t n = t.numel();
    const size_t nd = t.shape.size();
    // The checkpoint is checked against its published checksum before it is opened (ModelStore::Prepare), so
    // these never fire on the real file. They keep a damaged or foreign file from reading outside a buffer.
    const int64_t maxElems = int64_t(size / esz);   // what the storage holds
    if (n < 0 || t.stride.size() != nd || t.storageOffset < 0 || t.storageOffset > maxElems) {
        m_error = "malformed tensor (shape, stride or offset)";
        return false;
    }
    // Extent of the elements this tensor touches inside its storage.
    int64_t maxIndex = t.storageOffset;
    for (size_t d = 0; d < nd; ++d) {
        if (t.stride[d] < 0) { m_error = "malformed tensor (negative stride)"; return false; }
        if (t.shape[d] <= 1 || t.stride[d] == 0) continue;
        if (t.stride[d] > maxElems || t.shape[d] - 1 > (maxElems - maxIndex) / t.stride[d]) {
            m_error = "tensor exceeds its storage";
            return false;
        }
        maxIndex += (t.shape[d] - 1) * t.stride[d];
    }
    if (n == 0) { out.clear(); return true; }
    if (maxIndex >= maxElems) { m_error = "tensor exceeds its storage"; return false; }
    const uint64_t first = uint64_t(t.storageOffset) * esz, last = uint64_t(maxIndex + 1) * esz;
    if (last > size) { m_error = "tensor exceeds its storage"; return false; }
    if (uint64_t(n) > (uint64_t(1) << 31)) { m_error = "tensor too large"; return false; }   // 8 GB of float32
    std::vector<uint8_t> raw(size_t(last - first));
    if (!readAt(off + first, raw.data(), raw.size())) { m_error = "read error"; return false; }
    out.resize(size_t(n));
    auto load = [&](int64_t idx) -> float {      // idx relative to storageOffset
        const uint8_t* p = raw.data() + size_t(idx) * esz;
        if (esz == 4) { float f; std::memcpy(&f, p, 4); return f; }
        if (esz == 8) { double d; std::memcpy(&d, p, 8); return float(d); }
        const uint16_t h = uint16_t(p[0] | p[1] << 8);
        if (t.dtype == "float16") return HalfToFloat(h);
        const uint32_t bits = uint32_t(h) << 16;
        float f; std::memcpy(&f, &bits, 4); return f;
    };
    // Row-major walk over the shape, applying strides.
    std::vector<int64_t> idx(nd, 0);
    bool contiguous = true;
    int64_t expect = 1;
    for (size_t d = nd; d-- > 0;) {
        if (t.shape[d] != 1 && t.stride[d] != expect) contiguous = false;
        expect *= t.shape[d];
    }
    if (contiguous && esz == 4) {
        std::memcpy(out.data(), raw.data(), size_t(n) * 4);
        return true;
    }
    for (int64_t k = 0; k < n; ++k) {
        int64_t si = 0;
        for (size_t d = 0; d < nd; ++d) si += idx[d] * t.stride[d];
        out[size_t(k)] = load(si);
        for (size_t d = nd; d-- > 0;) {
            if (++idx[d] < t.shape[d]) break;
            idx[d] = 0;
        }
    }
    return true;
}

} // namespace rm::sep
