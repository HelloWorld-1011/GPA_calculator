#include "CurriculumParser.h"

#include <QFile>
#include <QHash>
#include <QSet>
#include <QRegularExpression>
#include <QStringDecoder>
#include <zlib.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

// ======================== Zlib / Flate 解压 ========================

QByteArray flateDecompress(const QByteArray &input, int predictor = 1, int columns = 1)
{
    if (input.isEmpty())
        return {};

    auto runInflate = [&](int windowBits, QByteArray &out) -> bool {
        out.clear();
        z_stream zs{};
        zs.next_in  = reinterpret_cast<Bytef *>(const_cast<char *>(input.constData()));
        zs.avail_in = static_cast<uInt>(input.size());

        if (inflateInit2(&zs, windowBits) != Z_OK)
            return false;

        char buf[16384];
        int ret = Z_OK;
        constexpr qsizetype kMaxOut = 32 * 1024 * 1024; // 单流上限 32MB 防止异常膨胀

        while (ret == Z_OK) {
            zs.next_out  = reinterpret_cast<Bytef *>(buf);
            zs.avail_out = sizeof(buf);
            ret = inflate(&zs, Z_NO_FLUSH);
            if (ret == Z_OK || ret == Z_STREAM_END || ret == Z_BUF_ERROR) {
                const qsizetype have = static_cast<qsizetype>(sizeof(buf) - zs.avail_out);
                if (have > 0)
                    out.append(buf, have);
                if (out.size() > kMaxOut) {
                    inflateEnd(&zs);
                    return false;
                }
                if (ret == Z_BUF_ERROR && zs.avail_in == 0)
                    break;
            }
        }
        inflateEnd(&zs);
        return !out.isEmpty() && (ret == Z_STREAM_END || ret == Z_OK || ret == Z_BUF_ERROR);
    };

    QByteArray raw;
    if (!runInflate(MAX_WBITS, raw)) {
        // 兼容少数无 zlib 头的原始 deflate 流
        if (!runInflate(-MAX_WBITS, raw))
            return {};
    }

    // PNG Predictor 逆滤波（主要出现在 PDF 1.5+ 压缩流）
    if (predictor >= 10 && columns > 0) {
        const int stride = columns;
        const int rowSize = stride + 1;
        if (rowSize > 1 && raw.size() >= rowSize) {
            const int rows = static_cast<int>(raw.size() / rowSize);
            QByteArray decoded(rows * stride, Qt::Uninitialized);
            QByteArray prevRow(stride, 0);

            auto paeth = [](int a, int b, int c) -> uint8_t {
                int p = a + b - c;
                int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
                if (pb <= pc)             return static_cast<uint8_t>(b);
                return static_cast<uint8_t>(c);
            };

            for (int r = 0; r < rows; ++r) {
                const uint8_t *src = reinterpret_cast<const uint8_t *>(raw.constData() + r * rowSize);
                uint8_t *dst = reinterpret_cast<uint8_t *>(decoded.data() + r * stride);
                const uint8_t filter = src[0];
                const uint8_t *px = src + 1;
                const uint8_t *up = reinterpret_cast<const uint8_t *>(prevRow.constData());

                for (int i = 0; i < stride; ++i) {
                    const uint8_t left   = (i > 0) ? dst[i - 1] : 0;
                    const uint8_t above  = up[i];
                    const uint8_t upLeft = (i > 0) ? up[i - 1] : 0;
                    switch (filter) {
                    case 0: dst[i] = px[i]; break;
                    case 1: dst[i] = static_cast<uint8_t>(px[i] + left); break;
                    case 2: dst[i] = static_cast<uint8_t>(px[i] + above); break;
                    case 3: dst[i] = static_cast<uint8_t>(px[i] + ((left + above) >> 1)); break;
                    case 4: dst[i] = static_cast<uint8_t>(px[i] + paeth(left, above, upLeft)); break;
                    default: dst[i] = px[i]; break;
                    }
                }
                memcpy(prevRow.data(), dst, stride);
            }
            return decoded;
        }
    }

    return raw;
}

// ======================== PDF 基础语法解析 ========================

inline bool isPdfSpace(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return u == 0 || u == '\t' || u == '\n' || u == '\f' || u == '\r' || u == ' ';
}

inline bool isPdfDelim(char c)
{
    return c == '(' || c == ')' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

inline int hexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void skipWsAndComments(const QByteArray &buf, qsizetype &pos)
{
    const qsizetype n = buf.size();
    while (pos < n) {
        if (isPdfSpace(buf[pos])) {
            ++pos;
        } else if (buf[pos] == '%') {
            while (pos < n && buf[pos] != '\n' && buf[pos] != '\r')
                ++pos;
        } else {
            break;
        }
    }
}

QByteArray readLiteralString(const QByteArray &buf, qsizetype &pos)
{
    QByteArray out;
    const qsizetype n = buf.size();
    if (pos >= n || buf[pos] != '(')
        return out;
    ++pos;
    int depth = 1;
    while (pos < n && depth > 0) {
        char c = buf[pos++];
        if (c == '\\') {
            if (pos >= n) break;
            char e = buf[pos++];
            if (e >= '0' && e <= '7') {
                int oct = e - '0';
                for (int k = 0; k < 2 && pos < n && buf[pos] >= '0' && buf[pos] <= '7'; ++k)
                    oct = (oct << 3) + (buf[pos++] - '0');
                out.append(static_cast<char>(oct & 0xFF));
            } else {
                switch (e) {
                case 'n': out.append('\n'); break;
                case 'r': out.append('\r'); break;
                case 't': out.append('\t'); break;
                case 'b': out.append('\b'); break;
                case 'f': out.append('\f'); break;
                case '\r':
                    if (pos < n && buf[pos] == '\n') ++pos;
                    break;
                case '\n':
                    break;
                default: out.append(e); break;
                }
            }
        } else if (c == '(') {
            ++depth;
            out.append('(');
        } else if (c == ')') {
            --depth;
            if (depth > 0)
                out.append(')');
        } else {
            out.append(c);
        }
    }
    return out;
}

QByteArray readHexString(const QByteArray &buf, qsizetype &pos)
{
    QByteArray out;
    const qsizetype n = buf.size();
    if (pos >= n || buf[pos] != '<')
        return out;
    ++pos;
    int hi = -1;
    while (pos < n) {
        char c = buf[pos++];
        if (c == '>')
            break;
        if (isPdfSpace(c))
            continue;
        int v = hexVal(c);
        if (v < 0)
            continue;
        if (hi < 0) {
            hi = v;
        } else {
            out.append(static_cast<char>((hi << 4) | v));
            hi = -1;
        }
    }
    if (hi >= 0)
        out.append(static_cast<char>(hi << 4));
    return out;
}

QByteArray readPdfName(const QByteArray &buf, qsizetype &pos)
{
    QByteArray out;
    const qsizetype n = buf.size();
    if (pos >= n || buf[pos] != '/')
        return out;
    ++pos;
    while (pos < n && !isPdfSpace(buf[pos]) && !isPdfDelim(buf[pos])) {
        if (buf[pos] == '#' && pos + 2 < n && hexVal(buf[pos + 1]) >= 0 && hexVal(buf[pos + 2]) >= 0) {
            out.append(static_cast<char>((hexVal(buf[pos + 1]) << 4) | hexVal(buf[pos + 2])));
            pos += 3;
        } else {
            out.append(buf[pos++]);
        }
    }
    return out;
}

struct PdfVal {
    enum Type { Null, Bool, Number, String, Name, Array, Dict, Ref } type = Null;
    double numVal = 0.0;
    bool boolVal = false;
    QByteArray strVal;
    int refNum = -1;
    QVector<PdfVal> arrVal;
    QHash<QByteArray, PdfVal> dictVal;

    bool isRef() const  { return type == Ref; }
    bool isDict() const { return type == Dict; }
    bool isArr() const  { return type == Array; }
    int asInt(int def = 0) const { return type == Number ? static_cast<int>(std::llround(numVal)) : def; }
    double asDouble(double def = 0.0) const { return type == Number ? numVal : def; }
    QByteArray asName() const { return type == Name ? strVal : QByteArray(); }
};

PdfVal parsePdfVal(const QByteArray &buf, qsizetype &pos, int depth = 0)
{
    PdfVal v;
    if (depth > 32)
        return v;

    skipWsAndComments(buf, pos);
    const qsizetype n = buf.size();
    if (pos >= n)
        return v;

    const char c = buf[pos];
    if (c == '/') {
        v.type = PdfVal::Name;
        v.strVal = readPdfName(buf, pos);
        return v;
    }
    if (c == '(') {
        v.type = PdfVal::String;
        v.strVal = readLiteralString(buf, pos);
        return v;
    }
    if (c == '<') {
        if (pos + 1 < n && buf[pos + 1] == '<') {
            pos += 2;
            v.type = PdfVal::Dict;
            while (pos < n) {
                skipWsAndComments(buf, pos);
                if (pos >= n) break;
                if (pos + 1 < n && buf[pos] == '>' && buf[pos + 1] == '>') {
                    pos += 2;
                    break;
                }
                if (buf[pos] != '/') {
                    // 容错跳过异常 token
                    ++pos;
                    continue;
                }
                QByteArray key = readPdfName(buf, pos);
                PdfVal val = parsePdfVal(buf, pos, depth + 1);
                v.dictVal.insert(key, val);
            }
            return v;
        }
        v.type = PdfVal::String;
        v.strVal = readHexString(buf, pos);
        return v;
    }
    if (c == '[') {
        ++pos;
        v.type = PdfVal::Array;
        while (pos < n) {
            skipWsAndComments(buf, pos);
            if (pos >= n) break;
            if (buf[pos] == ']') {
                ++pos;
                break;
            }
            v.arrVal.push_back(parsePdfVal(buf, pos, depth + 1));
        }
        return v;
    }
    if (c == ']' || c == '>') {
        ++pos;
        return v;
    }

    // 读取普通词（数字 / true / false / null / 间接引用 N G R）
    qsizetype start = pos;
    while (pos < n && !isPdfSpace(buf[pos]) && !isPdfDelim(buf[pos]))
        ++pos;
    QByteArray tok = buf.mid(start, pos - start);
    if (tok == "true")  { v.type = PdfVal::Bool; v.boolVal = true;  return v; }
    if (tok == "false") { v.type = PdfVal::Bool; v.boolVal = false; return v; }
    if (tok == "null")  { return v; }

    bool okNum = false;
    double d = tok.toDouble(&okNum);
    if (okNum) {
        // 向前探测是否为 "N G R" 间接对象引用
        if (!tok.contains('.') && d >= 0) {
            qsizetype save = pos;
            skipWsAndComments(buf, save);
            qsizetype s2 = save;
            while (save < n && buf[save] >= '0' && buf[save] <= '9')
                ++save;
            if (save > s2 && (save == n || isPdfSpace(buf[save]) || isPdfDelim(buf[save]))) {
                skipWsAndComments(buf, save);
                if (save < n && buf[save] == 'R' &&
                    (save + 1 == n || isPdfSpace(buf[save + 1]) || isPdfDelim(buf[save + 1]))) {
                    pos = save + 1;
                    v.type = PdfVal::Ref;
                    v.refNum = static_cast<int>(d);
                    return v;
                }
            }
        }
        v.type = PdfVal::Number;
        v.numVal = d;
    } else {
        v.type = PdfVal::Name;
        v.strVal = tok;
    }
    return v;
}

// ======================== PDF 文档对象表 ========================

struct PdfObject {
    PdfVal val;
    QByteArray rawStream;
    bool hasStream = false;
};

class PdfDoc
{
public:
    QHash<int, PdfObject> objects;
    int catalogObj = -1;

    const PdfVal &resolve(const PdfVal &v, int depth = 0) const
    {
        static const PdfVal kNull;
        if (depth > 16)
            return kNull;
        if (v.isRef()) {
            auto it = objects.find(v.refNum);
            if (it == objects.end())
                return kNull;
            return resolve(it->val, depth + 1);
        }
        return v;
    }

    QByteArray getStreamData(int objNum) const
    {
        auto it = objects.find(objNum);
        if (it == objects.end() || !it->hasStream)
            return {};
        return decodeObjectStream(*it);
    }

    QByteArray decodeObjectStream(const PdfObject &obj) const
    {
        if (!obj.hasStream)
            return {};
        if (!obj.val.isDict())
            return obj.rawStream;

        const auto &d = obj.val.dictVal;
        const PdfVal &filterVal = resolve(d.value("Filter"));
        QVector<QByteArray> filters;
        if (filterVal.type == PdfVal::Name) {
            filters.push_back(filterVal.strVal);
        } else if (filterVal.isArr()) {
            for (const PdfVal &fv : filterVal.arrVal)
                filters.push_back(resolve(fv).asName());
        }

        if (filters.isEmpty())
            return obj.rawStream;

        // 读取可选的 DecodeParms (PNG Predictor)
        int predictor = 1, columns = 1;
        PdfVal dp = resolve(d.value("DecodeParms"));
        if (dp.isArr() && !dp.arrVal.isEmpty())
            dp = resolve(dp.arrVal.first());
        if (dp.isDict()) {
            predictor = resolve(dp.dictVal.value("Predictor")).asInt(1);
            columns   = resolve(dp.dictVal.value("Columns")).asInt(1);
        }

        QByteArray cur = obj.rawStream;
        for (const QByteArray &f : filters) {
            if (f == "FlateDecode" || f == "Fl") {
                cur = flateDecompress(cur, predictor, columns);
            } else if (f == "ASCIIHexDecode" || f == "AHx") {
                qsizetype p = 0;
                QByteArray wrapped = "<" + cur + ">";
                cur = readHexString(wrapped, p);
            }
            if (cur.isEmpty())
                break;
        }
        return cur;
    }
};

bool loadPdfDoc(const QByteArray &raw, PdfDoc &doc)
{
    const qsizetype n = raw.size();
    qsizetype pos = 0;

    // 扫描顶层 "N G obj ... endobj"，跳过二进制 stream 内部字节
    while (pos < n) {
        skipWsAndComments(raw, pos);
        if (pos >= n)
            break;

        // 匹配 trailer 字典以定位 /Root
        if (pos + 7 <= n && memcmp(raw.constData() + pos, "trailer", 7) == 0 &&
            (pos + 7 == n || isPdfSpace(raw[pos + 7]) || isPdfDelim(raw[pos + 7]))) {
            pos += 7;
            PdfVal tr = parsePdfVal(raw, pos);
            if (tr.isDict() && tr.dictVal.value("Root").isRef())
                doc.catalogObj = tr.dictVal.value("Root").refNum;
            continue;
        }

        if (raw[pos] >= '0' && raw[pos] <= '9') {
            qsizetype p1 = pos;
            int objNum = 0;
            while (p1 < n && raw[p1] >= '0' && raw[p1] <= '9')
                objNum = objNum * 10 + (raw[p1++] - '0');
            if (p1 < n && isPdfSpace(raw[p1])) {
                while (p1 < n && isPdfSpace(raw[p1])) ++p1;
                qsizetype p2 = p1;
                while (p2 < n && raw[p2] >= '0' && raw[p2] <= '9') ++p2;
                if (p2 > p1 && p2 < n && isPdfSpace(raw[p2])) {
                    while (p2 < n && isPdfSpace(raw[p2])) ++p2;
                    if (p2 + 3 <= n && memcmp(raw.constData() + p2, "obj", 3) == 0 &&
                        (p2 + 3 == n || isPdfSpace(raw[p2 + 3]) || isPdfDelim(raw[p2 + 3]))) {
                        pos = p2 + 3;
                        PdfObject obj;
                        obj.val = parsePdfVal(raw, pos);

                        if (obj.val.isDict() && obj.val.dictVal.value("Type").asName() == "Catalog")
                            doc.catalogObj = objNum;
                        if (obj.val.isDict() && obj.val.dictVal.value("Type").asName() == "XRef" &&
                            obj.val.dictVal.value("Root").isRef()) {
                            doc.catalogObj = obj.val.dictVal.value("Root").refNum;
                        }

                        skipWsAndComments(raw, pos);
                        if (pos + 6 <= n && memcmp(raw.constData() + pos, "stream", 6) == 0) {
                            pos += 6;
                            if (pos < n && raw[pos] == '\r') ++pos;
                            if (pos < n && raw[pos] == '\n') ++pos;
                            const qsizetype streamStart = pos;

                            qsizetype streamEnd = -1;
                            if (obj.val.isDict()) {
                                const PdfVal &lenV = obj.val.dictVal.value("Length");
                                if (lenV.type == PdfVal::Number) {
                                    qsizetype len = static_cast<qsizetype>(lenV.asInt(-1));
                                    if (len >= 0 && streamStart + len <= n) {
                                        qsizetype probe = raw.indexOf("endstream", std::max<qsizetype>(streamStart, streamStart + len - 2));
                                        if (probe >= streamStart && probe <= streamStart + len + 16)
                                            streamEnd = streamStart + len;
                                    }
                                }
                            }
                            if (streamEnd < 0) {
                                qsizetype endPos = raw.indexOf("endstream", streamStart);
                                if (endPos < 0)
                                    endPos = n;
                                streamEnd = endPos;
                                if (streamEnd > streamStart && raw[streamEnd - 1] == '\n') --streamEnd;
                                if (streamEnd > streamStart && raw[streamEnd - 1] == '\r') --streamEnd;
                            }

                            obj.hasStream = true;
                            obj.rawStream = raw.mid(streamStart, std::max<qsizetype>(0, streamEnd - streamStart));
                            qsizetype afterEnd = raw.indexOf("endstream", streamEnd);
                            pos = (afterEnd >= 0) ? (afterEnd + 9) : streamEnd;
                        }

                        doc.objects.insert(objNum, std::move(obj));
                        continue;
                    }
                }
            }
        }

        // 跳到下一个空白或分隔符之后继续扫描
        while (pos < n && !isPdfSpace(raw[pos]))
            ++pos;
    }

    // 第二遍：解包所有 PDF 1.5+ /Type /ObjStm 压缩对象流
    QVector<int> objStmIds;
    for (auto it = doc.objects.constBegin(); it != doc.objects.constEnd(); ++it) {
        if (it->hasStream && it->val.isDict() &&
            doc.resolve(it->val.dictVal.value("Type")).asName() == "ObjStm") {
            objStmIds.push_back(it.key());
        }
    }

    for (int stmId : objStmIds) {
        const PdfObject &stmObj = doc.objects[stmId];
        const int count = doc.resolve(stmObj.val.dictVal.value("N")).asInt(0);
        const int first = doc.resolve(stmObj.val.dictVal.value("First")).asInt(0);
        if (count <= 0 || first <= 0)
            continue;

        const QByteArray unpacked = doc.decodeObjectStream(stmObj);
        if (unpacked.size() <= first)
            continue;

        qsizetype hp = 0;
        QVector<QPair<int, int>> entries;
        entries.reserve(count);
        for (int i = 0; i < count; ++i) {
            PdfVal idVal  = parsePdfVal(unpacked, hp);
            PdfVal offVal = parsePdfVal(unpacked, hp);
            if (idVal.type != PdfVal::Number || offVal.type != PdfVal::Number)
                break;
            entries.push_back({idVal.asInt(), offVal.asInt()});
        }

        for (const auto &ent : entries) {
            const int subId = ent.first;
            const qsizetype subPos = static_cast<qsizetype>(first) + ent.second;
            if (subPos < 0 || subPos >= unpacked.size())
                continue;
            if (doc.objects.contains(subId))
                continue;
            qsizetype parsePos = subPos;
            PdfObject subObj;
            subObj.val = parsePdfVal(unpacked, parsePos);
            if (subObj.val.isDict() && subObj.val.dictVal.value("Type").asName() == "Catalog" && doc.catalogObj < 0)
                doc.catalogObj = subId;
            doc.objects.insert(subId, std::move(subObj));
        }
    }

    return !doc.objects.isEmpty();
}

// ======================== 字体编码与 ToUnicode CMap ========================

QString utf16BeBytesToString(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return {};
    if (bytes.size() == 1)
        return QString(QChar(static_cast<unsigned char>(bytes[0])));

    QVector<char16_t> units;
    units.reserve((bytes.size() + 1) / 2);
    for (qsizetype i = 0; i + 1 < bytes.size(); i += 2) {
        uint16_t u = (static_cast<uint16_t>(static_cast<unsigned char>(bytes[i])) << 8) |
                      static_cast<uint16_t>(static_cast<unsigned char>(bytes[i + 1]));
        if (u != 0)
            units.push_back(static_cast<char16_t>(u));
    }
    return QString::fromUtf16(units.constData(), units.size());
}

QString gbkBytesToString(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return {};
#ifdef Q_OS_WIN
    int wlen = MultiByteToWideChar(936, 0, bytes.constData(), static_cast<int>(bytes.size()), nullptr, 0);
    if (wlen > 0) {
        QVector<wchar_t> wbuf(wlen);
        MultiByteToWideChar(936, 0, bytes.constData(), static_cast<int>(bytes.size()), wbuf.data(), wlen);
        return QString::fromWCharArray(wbuf.constData(), wlen);
    }
#endif
    auto dec = QStringDecoder(QStringDecoder::System);
    return dec.decode(bytes);
}

struct CodeRange {
    uint32_t lo = 0;
    uint32_t hi = 0;
    int byteLen = 1;
};

struct FontDecoder {
    bool hasToUnicode = false;
    bool isTwoByteDefault = false;
    enum FallbackEnc { Latin1, Utf16BE, Gbk } fallback = Latin1;
    QVector<CodeRange> codeRanges;
    QHash<uint64_t, QString> cmap;          // key = (byteLen << 32) | code
    QHash<int, QString> diffGlyphs;         // /Differences 单字节字形映射

    static uint64_t makeKey(int byteLen, uint32_t code)
    {
        return (static_cast<uint64_t>(byteLen) << 32) | code;
    }

    QString decode(const QByteArray &raw) const
    {
        if (raw.isEmpty())
            return {};

        if (hasToUnicode) {
            QString out;
            qsizetype i = 0;
            const qsizetype n = raw.size();
            while (i < n) {
                int matchedLen = 0;
                uint32_t matchedCode = 0;

                // 先按 codespacerange 匹配字节宽度
                for (const CodeRange &cr : codeRanges) {
                    if (i + cr.byteLen <= n) {
                        uint32_t val = 0;
                        for (int b = 0; b < cr.byteLen; ++b)
                            val = (val << 8) | static_cast<unsigned char>(raw[i + b]);
                        if (val >= cr.lo && val <= cr.hi) {
                            matchedLen = cr.byteLen;
                            matchedCode = val;
                            break;
                        }
                    }
                }

                if (matchedLen == 0) {
                    matchedLen = (isTwoByteDefault && i + 2 <= n) ? 2 : 1;
                    for (int b = 0; b < matchedLen; ++b)
                        matchedCode = (matchedCode << 8) | static_cast<unsigned char>(raw[i + b]);
                }

                auto it = cmap.find(makeKey(matchedLen, matchedCode));
                if (it != cmap.end()) {
                    out += *it;
                } else if (matchedLen == 1 && diffGlyphs.contains(static_cast<int>(matchedCode))) {
                    out += diffGlyphs.value(static_cast<int>(matchedCode));
                } else if (matchedCode >= 0x20 && matchedCode <= 0x7E) {
                    out += QChar(matchedCode);
                }
                i += matchedLen;
            }
            return out;
        }

        if (fallback == Utf16BE)
            return utf16BeBytesToString(raw);
        if (fallback == Gbk)
            return gbkBytesToString(raw);

        QString out;
        out.reserve(raw.size());
        for (unsigned char ch : raw) {
            auto it = diffGlyphs.find(static_cast<int>(ch));
            if (it != diffGlyphs.end())
                out += *it;
            else if (ch >= 0x20 && ch != 0x7F)
                out += QChar(ch);
        }
        return out;
    }
};

void parseToUnicodeCMap(const QByteArray &cmapData, FontDecoder &dec)
{
    if (cmapData.isEmpty())
        return;

    auto bytesToCode = [](const QByteArray &b) -> uint32_t {
        uint32_t v = 0;
        for (unsigned char c : b)
            v = (v << 8) | c;
        return v;
    };

    const qsizetype n = cmapData.size();
    qsizetype pos = 0;

    while (pos < n) {
        skipWsAndComments(cmapData, pos);
        if (pos >= n) break;

        if (isPdfDelim(cmapData[pos])) {
            if (cmapData[pos] == '(') readLiteralString(cmapData, pos);
            else if (cmapData[pos] == '<' && pos + 1 < n && cmapData[pos + 1] != '<') readHexString(cmapData, pos);
            else ++pos;
            continue;
        }

        qsizetype s = pos;
        while (pos < n && !isPdfSpace(cmapData[pos]) && !isPdfDelim(cmapData[pos]))
            ++pos;
        const QByteArray kw = cmapData.mid(s, pos - s);

        if (kw == "begincodespacerange") {
            while (pos < n) {
                skipWsAndComments(cmapData, pos);
                if (pos >= n) break;
                if (cmapData[pos] == '<') {
                    QByteArray loB = readHexString(cmapData, pos);
                    skipWsAndComments(cmapData, pos);
                    if (pos < n && cmapData[pos] == '<') {
                        QByteArray hiB = readHexString(cmapData, pos);
                        int len = std::max(1, static_cast<int>(loB.size()));
                        dec.codeRanges.push_back({bytesToCode(loB), bytesToCode(hiB), len});
                        if (len >= 2)
                            dec.isTwoByteDefault = true;
                    }
                } else {
                    qsizetype w = pos;
                    while (pos < n && !isPdfSpace(cmapData[pos]) && !isPdfDelim(cmapData[pos])) ++pos;
                    if (cmapData.mid(w, pos - w) == "endcodespacerange")
                        break;
                }
            }
        } else if (kw == "beginbfchar") {
            while (pos < n) {
                skipWsAndComments(cmapData, pos);
                if (pos >= n) break;
                if (cmapData[pos] == '<') {
                    QByteArray srcB = readHexString(cmapData, pos);
                    skipWsAndComments(cmapData, pos);
                    if (pos < n && cmapData[pos] == '<') {
                        QByteArray dstB = readHexString(cmapData, pos);
                        int len = std::max(1, static_cast<int>(srcB.size()));
                        if (len >= 2) dec.isTwoByteDefault = true;
                        QString uni = utf16BeBytesToString(dstB);
                        if (!uni.isEmpty())
                            dec.cmap.insert(FontDecoder::makeKey(len, bytesToCode(srcB)), uni);
                    }
                } else {
                    qsizetype w = pos;
                    while (pos < n && !isPdfSpace(cmapData[pos]) && !isPdfDelim(cmapData[pos])) ++pos;
                    if (cmapData.mid(w, pos - w) == "endbfchar")
                        break;
                }
            }
        } else if (kw == "beginbfrange") {
            while (pos < n) {
                skipWsAndComments(cmapData, pos);
                if (pos >= n) break;
                if (cmapData[pos] == '<') {
                    QByteArray loB = readHexString(cmapData, pos);
                    skipWsAndComments(cmapData, pos);
                    if (pos >= n || cmapData[pos] != '<') continue;
                    QByteArray hiB = readHexString(cmapData, pos);
                    skipWsAndComments(cmapData, pos);
                    if (pos >= n) break;

                    const int len = std::max(1, static_cast<int>(loB.size()));
                    if (len >= 2) dec.isTwoByteDefault = true;
                    const uint32_t lo = bytesToCode(loB);
                    const uint32_t hi = bytesToCode(hiB);
                    if (hi < lo || (hi - lo) > 65535)
                        continue;

                    if (cmapData[pos] == '<') {
                        QByteArray dstStartB = readHexString(cmapData, pos);
                        QString baseStr = utf16BeBytesToString(dstStartB);
                        if (!baseStr.isEmpty()) {
                            for (uint32_t c = lo; c <= hi; ++c) {
                                QString mapped = baseStr;
                                char16_t last = mapped.at(mapped.size() - 1).unicode();
                                mapped[mapped.size() - 1] = QChar(static_cast<char16_t>(last + (c - lo)));
                                dec.cmap.insert(FontDecoder::makeKey(len, c), mapped);
                            }
                        }
                    } else if (cmapData[pos] == '[') {
                        ++pos;
                        uint32_t cur = lo;
                        while (pos < n) {
                            skipWsAndComments(cmapData, pos);
                            if (pos >= n) break;
                            if (cmapData[pos] == ']') { ++pos; break; }
                            if (cmapData[pos] == '<') {
                                QByteArray dB = readHexString(cmapData, pos);
                                if (cur <= hi) {
                                    QString uni = utf16BeBytesToString(dB);
                                    if (!uni.isEmpty())
                                        dec.cmap.insert(FontDecoder::makeKey(len, cur), uni);
                                    ++cur;
                                }
                            } else {
                                ++pos;
                            }
                        }
                    }
                } else {
                    qsizetype w = pos;
                    while (pos < n && !isPdfSpace(cmapData[pos]) && !isPdfDelim(cmapData[pos])) ++pos;
                    if (cmapData.mid(w, pos - w) == "endbfrange")
                        break;
                }
            }
        }
    }

    dec.hasToUnicode = !dec.cmap.isEmpty();
}

QString glyphNameToString(const QByteArray &g)
{
    static const QHash<QByteArray, QString> kMap = {
        {"space", " "}, {"nbspace", " "},
        {"zero", "0"}, {"one", "1"}, {"two", "2"}, {"three", "3"}, {"four", "4"},
        {"five", "5"}, {"six", "6"}, {"seven", "7"}, {"eight", "8"}, {"nine", "9"},
        {"period", "."}, {"comma", ","}, {"colon", ":"}, {"semicolon", ";"},
        {"hyphen", "-"}, {"minus", "-"}, {"endash", "-"}, {"emdash", "—"},
        {"asciitilde", "~"}, {"tilde", "~"}, {"slash", "/"},
        {"parenleft", "("}, {"parenright", ")"}, {"bracketleft", "["}, {"bracketright", "]"},
        {"plus", "+"}, {"equal", "="}, {"greater", ">"}, {"less", "<"}, {" greaterequal", "≥"}
    };
    if (g.size() == 1 && g[0] >= 0x21 && g[0] <= 0x7E)
        return QString(QChar(g[0]));
    auto it = kMap.find(g);
    if (it != kMap.end())
        return *it;
    if (g.startsWith("uni") && g.size() >= 7) {
        bool ok = false;
        uint code = g.mid(3, 4).toUInt(&ok, 16);
        if (ok && code > 0)
            return QString(QChar(code));
    }
    if ((g.startsWith('u') || g.startsWith('U')) && g.size() >= 5 && g.size() <= 6) {
        bool ok = false;
        uint code = g.mid(1).toUInt(&ok, 16);
        if (ok && code > 0 && code <= 0x10FFFF)
            return QString::fromUcs4(reinterpret_cast<const char32_t *>(&code), 1);
    }
    return {};
}

FontDecoder buildFontDecoder(const PdfDoc &doc, const PdfVal &fontRefOrDict)
{
    FontDecoder dec;
    const PdfVal &fd = doc.resolve(fontRefOrDict);
    if (!fd.isDict())
        return dec;

    // 1. 优先读取 /ToUnicode CMap
    PdfVal toUniRef = fd.dictVal.value("ToUnicode");
    if (!toUniRef.isRef() && fd.dictVal.contains("DescendantFonts")) {
        const PdfVal &dfArr = doc.resolve(fd.dictVal.value("DescendantFonts"));
        if (dfArr.isArr() && !dfArr.arrVal.isEmpty()) {
            const PdfVal &subFd = doc.resolve(dfArr.arrVal.first());
            if (subFd.isDict())
                toUniRef = subFd.dictVal.value("ToUnicode");
        }
    }
    if (toUniRef.isRef())
        parseToUnicodeCMap(doc.getStreamData(toUniRef.refNum), dec);

    // 2. 检查 /Encoding（处理 /Differences 或 CJK 预定义编码兜底）
    const PdfVal &enc = doc.resolve(fd.dictVal.value("Encoding"));
    if (enc.type == PdfVal::Name) {
        const QByteArray en = enc.strVal;
        if (en.contains("UniGB-UCS2") || en.contains("UniGB-UTF16"))
            dec.fallback = FontDecoder::Utf16BE;
        else if (en.contains("GBK") || en.contains("GBpc") || en.contains("GB-EUC") || en.contains("GB18030"))
            dec.fallback = FontDecoder::Gbk;
    } else if (enc.isDict() && enc.dictVal.contains("Differences")) {
        const PdfVal &diffs = doc.resolve(enc.dictVal.value("Differences"));
        if (diffs.isArr()) {
            int curCode = 0;
            for (const PdfVal &item : diffs.arrVal) {
                if (item.type == PdfVal::Number) {
                    curCode = item.asInt();
                } else if (item.type == PdfVal::Name) {
                    QString gs = glyphNameToString(item.strVal);
                    if (!gs.isEmpty())
                        dec.diffGlyphs.insert(curCode, gs);
                    ++curCode;
                }
            }
        }
    }

    // 检查 CIDSystemInfo 是否为无 ToUnicode 的 GB1 字体
    if (!dec.hasToUnicode && dec.fallback == FontDecoder::Latin1 && fd.dictVal.contains("DescendantFonts")) {
        const PdfVal &dfArr = doc.resolve(fd.dictVal.value("DescendantFonts"));
        if (dfArr.isArr() && !dfArr.arrVal.isEmpty()) {
            const PdfVal &subFd = doc.resolve(dfArr.arrVal.first());
            if (subFd.isDict()) {
                const PdfVal &csi = doc.resolve(subFd.dictVal.value("CIDSystemInfo"));
                if (csi.isDict() && doc.resolve(csi.dictVal.value("Ordering")).strVal.contains("GB1")) {
                    if (enc.type == PdfVal::Name && enc.strVal.contains("Identity"))
                        dec.fallback = FontDecoder::Utf16BE;
                    else
                        dec.fallback = FontDecoder::Gbk;
                }
            }
        }
    }

    return dec;
}

// ======================== 页面内容流解释与视觉行拼装 ========================

struct Mat2D {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    static Mat2D mul(const Mat2D &m1, const Mat2D &m2)
    {
        return {
            m1.a * m2.a + m1.b * m2.c,
            m1.a * m2.b + m1.b * m2.d,
            m1.c * m2.a + m1.d * m2.c,
            m1.c * m2.b + m1.d * m2.d,
            m1.e * m2.a + m1.f * m2.c + m2.e,
            m1.e * m2.b + m1.f * m2.d + m2.f
        };
    }
};

struct TextFrag {
    double x = 0;
    double y = 0;
    double approxEndX = 0;
    int    seq = 0;
    QString text;
};

struct StreamTok {
    enum Kind { Num, Str, Name, Arr, Op } kind = Op;
    double num = 0;
    QByteArray bytes;
    QVector<StreamTok> arr;
};

bool nextStreamToken(const QByteArray &buf, qsizetype &pos, StreamTok &out, int depth = 0)
{
    if (depth > 16)
        return false;
    skipWsAndComments(buf, pos);
    const qsizetype n = buf.size();
    if (pos >= n)
        return false;

    const char c = buf[pos];
    if (c == '(') {
        out = {};
        out.kind = StreamTok::Str;
        out.bytes = readLiteralString(buf, pos);
        return true;
    }
    if (c == '<') {
        if (pos + 1 < n && buf[pos + 1] == '<') {
            // 跳过内联字典 << ... >>
            parsePdfVal(buf, pos);
            return nextStreamToken(buf, pos, out, depth + 1);
        }
        out = {};
        out.kind = StreamTok::Str;
        out.bytes = readHexString(buf, pos);
        return true;
    }
    if (c == '>') {
        ++pos;
        return nextStreamToken(buf, pos, out, depth + 1);
    }
    if (c == '/') {
        out = {};
        out.kind = StreamTok::Name;
        out.bytes = readPdfName(buf, pos);
        return true;
    }
    if (c == '[') {
        ++pos;
        out = {};
        out.kind = StreamTok::Arr;
        while (pos < n) {
            skipWsAndComments(buf, pos);
            if (pos >= n) break;
            if (buf[pos] == ']') { ++pos; break; }
            StreamTok elem;
            if (!nextStreamToken(buf, pos, elem, depth + 1))
                break;
            out.arr.push_back(std::move(elem));
        }
        return true;
    }
    if (c == ']') {
        ++pos;
        return nextStreamToken(buf, pos, out, depth + 1);
    }

    qsizetype s = pos;
    while (pos < n && !isPdfSpace(buf[pos]) && !isPdfDelim(buf[pos]))
        ++pos;
    QByteArray tok = buf.mid(s, pos - s);

    // 跳过内联图片 BI ... ID ... EI
    if (tok == "BI") {
        while (pos < n) {
            qsizetype idPos = buf.indexOf("EI", pos);
            if (idPos < 0) { pos = n; break; }
            bool beforeOk = (idPos > 0 && isPdfSpace(buf[idPos - 1]));
            bool afterOk  = (idPos + 2 == n || isPdfSpace(buf[idPos + 2]) || isPdfDelim(buf[idPos + 2]));
            pos = idPos + 2;
            if (beforeOk && afterOk)
                break;
        }
        return nextStreamToken(buf, pos, out, depth + 1);
    }

    bool okNum = false;
    double d = tok.toDouble(&okNum);
    out = {};
    if (okNum) {
        out.kind = StreamTok::Num;
        out.num  = d;
    } else {
        out.kind  = StreamTok::Op;
        out.bytes = tok;
    }
    return true;
}

void interpretContentStream(const PdfDoc &doc,
                            const QByteArray &content,
                            const QHash<QByteArray, FontDecoder> &fonts,
                            const QHash<QByteArray, PdfVal> &xobjects,
                            Mat2D initCtm,
                            QVector<TextFrag> &frags,
                            int &seqCounter,
                            int formDepth = 0)
{
    if (content.isEmpty() || formDepth > 5)
        return;

    struct GState {
        Mat2D ctm;
        QByteArray fontName;
        double fontSize = 10.5;
        double leading  = 0.0;
        double charSpace = 0.0;
    };

    GState gs;
    gs.ctm = initCtm;
    QVector<GState> gsStack;
    Mat2D tm, tlm;
    FontDecoder defaultDecoder;

    auto currentFont = [&]() -> const FontDecoder & {
        auto it = fonts.find(gs.fontName);
        return (it != fonts.end()) ? *it : defaultDecoder;
    };

    auto emitDecoded = [&](const QString &str) {
        if (str.isEmpty())
            return;
        const Mat2D dev = Mat2D::mul(tm, gs.ctm);
        const double scale = std::hypot(dev.a, dev.b);
        const double effSize = std::max(4.0, std::abs(gs.fontSize) * (scale > 1e-4 ? scale : 1.0));
        double widthEst = 0.0;
        for (QChar ch : str)
            widthEst += (ch.unicode() > 0x7F ? 1.0 : 0.55) * effSize;

        frags.push_back({dev.e, dev.f, dev.e + widthEst, seqCounter++, str});
        const double localAdv = (scale > 1e-4) ? (widthEst / scale) : widthEst;
        tm.e += localAdv;
    };

    QVector<StreamTok> args;
    qsizetype pos = 0;
    StreamTok tok;

    while (nextStreamToken(content, pos, tok)) {
        if (tok.kind != StreamTok::Op) {
            args.push_back(std::move(tok));
            if (args.size() > 64)
                args.remove(0, 32);
            continue;
        }

        const QByteArray &op = tok.bytes;
        const int ac = args.size();

        if (op == "q") {
            gsStack.push_back(gs);
        } else if (op == "Q") {
            if (!gsStack.isEmpty())
                gs = gsStack.takeLast();
        } else if (op == "cm" && ac >= 6) {
            Mat2D m{args[ac - 6].num, args[ac - 5].num, args[ac - 4].num,
                    args[ac - 3].num, args[ac - 2].num, args[ac - 1].num};
            gs.ctm = Mat2D::mul(m, gs.ctm);
        } else if (op == "BT") {
            tm = tlm = Mat2D{};
        } else if (op == "Tf" && ac >= 2) {
            gs.fontName = args[ac - 2].bytes;
            gs.fontSize = args[ac - 1].num;
        } else if (op == "TL" && ac >= 1) {
            gs.leading = args[ac - 1].num;
        } else if (op == "Tc" && ac >= 1) {
            gs.charSpace = args[ac - 1].num;
        } else if (op == "Tm" && ac >= 6) {
            tm = tlm = Mat2D{args[ac - 6].num, args[ac - 5].num, args[ac - 4].num,
                             args[ac - 3].num, args[ac - 2].num, args[ac - 1].num};
        } else if (op == "Td" && ac >= 2) {
            tm = tlm = Mat2D::mul(Mat2D{1, 0, 0, 1, args[ac - 2].num, args[ac - 1].num}, tlm);
        } else if (op == "TD" && ac >= 2) {
            gs.leading = -args[ac - 1].num;
            tm = tlm = Mat2D::mul(Mat2D{1, 0, 0, 1, args[ac - 2].num, args[ac - 1].num}, tlm);
        } else if (op == "T*") {
            tm = tlm = Mat2D::mul(Mat2D{1, 0, 0, 1, 0, -gs.leading}, tlm);
        } else if (op == "Tj" && ac >= 1 && args[ac - 1].kind == StreamTok::Str) {
            emitDecoded(currentFont().decode(args[ac - 1].bytes));
        } else if (op == "'" && ac >= 1 && args[ac - 1].kind == StreamTok::Str) {
            tm = tlm = Mat2D::mul(Mat2D{1, 0, 0, 1, 0, -gs.leading}, tlm);
            emitDecoded(currentFont().decode(args[ac - 1].bytes));
        } else if (op == "\"" && ac >= 3 && args[ac - 1].kind == StreamTok::Str) {
            tm = tlm = Mat2D::mul(Mat2D{1, 0, 0, 1, 0, -gs.leading}, tlm);
            emitDecoded(currentFont().decode(args[ac - 1].bytes));
        } else if (op == "TJ" && ac >= 1 && args[ac - 1].kind == StreamTok::Arr) {
            const FontDecoder &fd = currentFont();
            QString run;
            for (const StreamTok &el : args[ac - 1].arr) {
                if (el.kind == StreamTok::Str) {
                    run += fd.decode(el.bytes);
                } else if (el.kind == StreamTok::Num) {
                    if (el.num <= -180.0) {
                        // 较大负字距代表空格或跨列位移：先输出前一段，再同步推进坐标
                        emitDecoded(run);
                        run.clear();
                        tm.e += (-el.num / 1000.0) * std::abs(gs.fontSize);
                    } else if (std::abs(el.num) > 1e-3 && run.isEmpty()) {
                        tm.e += (-el.num / 1000.0) * std::abs(gs.fontSize);
                    }
                }
            }
            emitDecoded(run);
        } else if (op == "Do" && ac >= 1 && args[ac - 1].kind == StreamTok::Name) {
            const QByteArray xname = args[ac - 1].bytes;
            if (xobjects.contains(xname)) {
                const PdfVal xRef = xobjects.value(xname);
                const PdfVal &xDict = doc.resolve(xRef);
                if (xRef.isRef() && xDict.isDict() &&
                    doc.resolve(xDict.dictVal.value("Subtype")).asName() == "Form") {
                    Mat2D formCtm = gs.ctm;
                    const PdfVal &matV = doc.resolve(xDict.dictVal.value("Matrix"));
                    if (matV.isArr() && matV.arrVal.size() >= 6) {
                        Mat2D fm{matV.arrVal[0].asDouble(1), matV.arrVal[1].asDouble(0),
                                 matV.arrVal[2].asDouble(0), matV.arrVal[3].asDouble(1),
                                 matV.arrVal[4].asDouble(0), matV.arrVal[5].asDouble(0)};
                        formCtm = Mat2D::mul(fm, formCtm);
                    }

                    QHash<QByteArray, FontDecoder> subFonts = fonts;
                    QHash<QByteArray, PdfVal> subXObjs = xobjects;
                    const PdfVal &res = doc.resolve(xDict.dictVal.value("Resources"));
                    if (res.isDict()) {
                        const PdfVal &fDict = doc.resolve(res.dictVal.value("Font"));
                        if (fDict.isDict()) {
                            for (auto it = fDict.dictVal.constBegin(); it != fDict.dictVal.constEnd(); ++it)
                                subFonts.insert(it.key(), buildFontDecoder(doc, it.value()));
                        }
                        const PdfVal &xoDict = doc.resolve(res.dictVal.value("XObject"));
                        if (xoDict.isDict()) {
                            for (auto it = xoDict.dictVal.constBegin(); it != xoDict.dictVal.constEnd(); ++it)
                                subXObjs.insert(it.key(), it.value());
                        }
                    }

                    interpretContentStream(doc, doc.getStreamData(xRef.refNum),
                                           subFonts, subXObjs, formCtm, frags, seqCounter, formDepth + 1);
                }
            }
        }

        args.clear();
    }
}

QString assemblePageText(QVector<TextFrag> &frags)
{
    if (frags.isEmpty())
        return {};

    // 按页面 Y 坐标从上往下分桶（同一行容差约 3.5pt）
    struct LineBucket {
        double refY = 0;
        QVector<TextFrag> items;
    };
    QVector<LineBucket> lines;

    for (const TextFrag &f : frags) {
        if (f.text.isEmpty())
            continue;
        int matched = -1;
        double bestDy = 3.6;
        for (int i = 0; i < lines.size(); ++i) {
            double dy = std::abs(lines[i].refY - f.y);
            if (dy < bestDy) {
                bestDy = dy;
                matched = i;
            }
        }
        if (matched < 0) {
            lines.push_back({f.y, {f}});
        } else {
            lines[matched].items.push_back(f);
        }
    }

    std::sort(lines.begin(), lines.end(), [](const LineBucket &a, const LineBucket &b) {
        return a.refY > b.refY; // PDF 原点在左下角，Y 越大越靠上
    });

    QStringList pageLines;
    pageLines.reserve(lines.size());
    for (LineBucket &line : lines) {
        std::sort(line.items.begin(), line.items.end(), [](const TextFrag &a, const TextFrag &b) {
            if (std::abs(a.x - b.x) > 1.5)
                return a.x < b.x;
            return a.seq < b.seq;
        });

        QString s;
        double prevEndX = -1e9;
        for (int i = 0; i < line.items.size(); ++i) {
            const TextFrag &it = line.items[i];
            if (i > 0 && (it.x - prevEndX) > 8.0 && !s.endsWith(' ') && !it.text.startsWith(' '))
                s += ' ';
            s += it.text;
            prevEndX = std::max(prevEndX, it.approxEndX);
        }
        s = s.trimmed();
        if (!s.isEmpty())
            pageLines.push_back(s);
    }

    return pageLines.join('\n');
}

void collectPages(const PdfDoc &doc,
                  const PdfVal &nodeRefOrDict,
                  QHash<QByteArray, PdfVal> inheritedFonts,
                  QHash<QByteArray, PdfVal> inheritedXObjs,
                  QVector<QPair<int, QPair<QHash<QByteArray, PdfVal>, QHash<QByteArray, PdfVal>>>> &outPages,
                  QSet<int> &visited)
{
    int objId = nodeRefOrDict.isRef() ? nodeRefOrDict.refNum : -1;
    if (objId >= 0) {
        if (visited.contains(objId))
            return;
        visited.insert(objId);
    }

    const PdfVal &nd = doc.resolve(nodeRefOrDict);
    if (!nd.isDict())
        return;

    const PdfVal &res = doc.resolve(nd.dictVal.value("Resources"));
    if (res.isDict()) {
        const PdfVal &fDict = doc.resolve(res.dictVal.value("Font"));
        if (fDict.isDict()) {
            for (auto it = fDict.dictVal.constBegin(); it != fDict.dictVal.constEnd(); ++it)
                inheritedFonts.insert(it.key(), it.value());
        }
        const PdfVal &xoDict = doc.resolve(res.dictVal.value("XObject"));
        if (xoDict.isDict()) {
            for (auto it = xoDict.dictVal.constBegin(); it != xoDict.dictVal.constEnd(); ++it)
                inheritedXObjs.insert(it.key(), it.value());
        }
    }

    const QByteArray type = doc.resolve(nd.dictVal.value("Type")).asName();
    if (type == "Pages" || nd.dictVal.contains("Kids")) {
        const PdfVal &kids = doc.resolve(nd.dictVal.value("Kids"));
        if (kids.isArr()) {
            for (const PdfVal &kid : kids.arrVal)
                collectPages(doc, kid, inheritedFonts, inheritedXObjs, outPages, visited);
        }
    } else if (type == "Page" || nd.dictVal.contains("Contents")) {
        if (objId >= 0)
            outPages.push_back({objId, {inheritedFonts, inheritedXObjs}});
    }
}

// 将全角数字 ０-９ 统一转为半角 0-9
QString normalizeFullWidthDigits(const QString &in)
{
    QString out = in;
    for (int i = 0; i < out.size(); ++i) {
        ushort u = out[i].unicode();
        if (u >= 0xFF10 && u <= 0xFF19)
            out[i] = QChar('0' + (u - 0xFF10));
    }
    return out;
}

} // namespace

// ======================== CurriculumParser 公开接口 ========================

QString CurriculumParser::extractPdfText(const QString &filePath, QString &errorMsg, bool english)
{
    auto L = [&](const QString &zh, const QString &en) { return english ? en : zh; };

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        errorMsg = L("无法打开该 PDF 文件。", "Cannot open the selected PDF file.");
        return {};
    }

    const QByteArray raw = file.readAll();
    file.close();
    if (!raw.startsWith("%PDF") && raw.indexOf("%PDF") < 0) {
        errorMsg = L("所选文件不是有效的 PDF 格式。", "The selected file is not a valid PDF document.");
        return {};
    }

    PdfDoc doc;
    if (!loadPdfDoc(raw, doc)) {
        errorMsg = L("无法解析 PDF 内部结构。", "Failed to parse PDF internal structure.");
        return {};
    }

    // 检查是否加密 PDF
    for (auto it = doc.objects.constBegin(); it != doc.objects.constEnd(); ++it) {
        if (it->val.isDict() && it->val.dictVal.contains("Encrypt")) {
            // 仅在无法解出文字时再报错，有些带空密码权限字典实际仍需解密
        }
    }

    using PageEntry = QPair<int, QPair<QHash<QByteArray, PdfVal>, QHash<QByteArray, PdfVal>>>;
    QVector<PageEntry> pages;
    QSet<int> visited;

    if (doc.catalogObj >= 0 && doc.objects.contains(doc.catalogObj)) {
        const PdfVal &cat = doc.objects[doc.catalogObj].val;
        if (cat.isDict() && cat.dictVal.contains("Pages")) {
            collectPages(doc, cat.dictVal.value("Pages"), {}, {}, pages, visited);
        }
    }

    // 兜底：若未通过 Pages 树收集到页面，直接按对象号顺序扫描所有 /Type /Page
    if (pages.isEmpty()) {
        QVector<int> pageIds;
        for (auto it = doc.objects.constBegin(); it != doc.objects.constEnd(); ++it) {
            if (it->val.isDict() && doc.resolve(it->val.dictVal.value("Type")).asName() == "Page")
                pageIds.push_back(it.key());
        }
        std::sort(pageIds.begin(), pageIds.end());
        for (int pid : pageIds) {
            QHash<QByteArray, PdfVal> fMap, xoMap;
            const PdfVal &res = doc.resolve(doc.objects[pid].val.dictVal.value("Resources"));
            if (res.isDict()) {
                const PdfVal &fd = doc.resolve(res.dictVal.value("Font"));
                if (fd.isDict())
                    for (auto fit = fd.dictVal.constBegin(); fit != fd.dictVal.constEnd(); ++fit)
                        fMap.insert(fit.key(), fit.value());
                const PdfVal &xd = doc.resolve(res.dictVal.value("XObject"));
                if (xd.isDict())
                    for (auto xit = xd.dictVal.constBegin(); xit != xd.dictVal.constEnd(); ++xit)
                        xoMap.insert(xit.key(), xit.value());
            }
            pages.push_back({pid, {fMap, xoMap}});
        }
    }

    QHash<int, FontDecoder> fontCache;
    QStringList allPageTexts;

    for (const PageEntry &pe : pages) {
        const int pageId = pe.first;
        const PdfVal &pageDict = doc.objects[pageId].val;
        if (!pageDict.isDict())
            continue;

        QHash<QByteArray, FontDecoder> pageFonts;
        for (auto fit = pe.second.first.constBegin(); fit != pe.second.first.constEnd(); ++fit) {
            if (fit.value().isRef()) {
                const int fid = fit.value().refNum;
                if (!fontCache.contains(fid))
                    fontCache.insert(fid, buildFontDecoder(doc, fit.value()));
                pageFonts.insert(fit.key(), fontCache.value(fid));
            } else {
                pageFonts.insert(fit.key(), buildFontDecoder(doc, fit.value()));
            }
        }

        QByteArray contentBytes;
        const PdfVal &contentsVal = doc.resolve(pageDict.dictVal.value("Contents"));
        if (pageDict.dictVal.value("Contents").isRef()) {
            contentBytes = doc.getStreamData(pageDict.dictVal.value("Contents").refNum);
        } else if (contentsVal.isArr()) {
            for (const PdfVal &cv : contentsVal.arrVal) {
                if (cv.isRef()) {
                    contentBytes.append(doc.getStreamData(cv.refNum));
                    contentBytes.append('\n');
                }
            }
        }

        QVector<TextFrag> frags;
        int seq = 0;
        interpretContentStream(doc, contentBytes, pageFonts, pe.second.second, Mat2D{}, frags, seq);
        QString pageTxt = assemblePageText(frags);
        if (!pageTxt.isEmpty())
            allPageTexts.push_back(pageTxt);
    }

    QString full = allPageTexts.join('\n');
    if (full.trimmed().isEmpty()) {
        errorMsg = L("未能从 PDF 中提取到文字（可能是纯图片扫描件或受密码保护的 PDF）。",
                     "Could not extract text from this PDF (it may be a scanned image or encrypted PDF).");
    }
    return full;
}

bool CurriculumParser::parseFromText(const QString &rawFullText,
                                     CurriculumPlan &outPlan,
                                     QString &errorMsg,
                                     bool english)
{
    auto L = [&](const QString &zh, const QString &en) { return english ? en : zh; };
    outPlan = {};

    QString fullText = normalizeFullWidthDigits(rawFullText);
    fullText.replace("\r\n", "\n");
    fullText.replace('\r', '\n');

    if (fullText.trimmed().isEmpty()) {
        errorMsg = L("PDF 文本内容为空。", "Extracted PDF text is empty.");
        return false;
    }

    // 1. 提取专业名称（如 "软件工程专业"、"计算机科学与技术专业"、"信息管理与信息系统专业（文理科生）"）
    {
        const int introIdx = fullText.indexOf(QRegularExpression("一\\s*[、.．]\\s*专业简介"));
        const QString headPart = (introIdx > 0) ? fullText.left(introIdx) : fullText.left(1200);
        const QStringList headLines = headPart.split('\n', Qt::SkipEmptyParts);
        static const QRegularExpression majorRe("^\\s*([^\\s·\\d。；，：:、]{2,26}专业(?:\\s*[（(][^）)\\n]+[）)])?)\\s*$");
        for (int i = headLines.size() - 1; i >= 0; --i) {
            const QString ln = headLines[i].trimmed();
            if (ln == "本科专业")
                continue;
            auto m = majorRe.match(ln);
            if (m.hasMatch()) {
                outPlan.majorName = m.captured(1).simplified();
                break;
            }
        }
    }

    // 2. 截取「四、毕业要求...」至「五、课程设置...」区间，避免误把第五部分课程表的学分抓进来
    int secStart = -1;
    {
        static const QRegularExpression startRe("(?:四\\s*[、.．]\\s*毕业要求|毕业要求及授予学位|毕业总学分)");
        auto m = startRe.match(fullText);
        if (m.hasMatch())
            secStart = m.capturedStart();
    }

    QString secText = (secStart >= 0) ? fullText.mid(secStart) : fullText;
    {
        static const QRegularExpression endRe("(?:\\n\\s*五\\s*[、.．]|\\n\\s*1\\.1\\s+公共)");
        auto m = endRe.match(secText);
        if (m.hasMatch() && m.capturedStart() > 20)
            secText = secText.left(m.capturedStart());
    }

    // 清理跨页页眉页脚（如 "·398· 北京大学本科培养方案（2025）·文科卷"）
    {
        QStringList cleanLines;
        static const QRegularExpression headerFooterRe(
            "^\\s*(?:[·•]\\s*\\d+\\s*[·•]\\s*北京大学.*|北京大学.*[·•]\\s*\\d+\\s*[·•]?)\\s*$");
        for (const QString &ln : secText.split('\n')) {
            if (!headerFooterRe.match(ln).hasMatch())
                cleanLines.push_back(ln);
        }
        secText = cleanLines.join('\n');
    }

    // 3. 提取毕业总学分（支持 "140" 或区间 "131～137"，取下限作为最低学分要求）
    {
        static const QRegularExpression totalRe(
            "毕业总学分\\s*[：:]?\\s*(\\d+(?:\\.\\d+)?)\\s*(?:[~～〜\\-－—–至]\\s*(\\d+(?:\\.\\d+)?))?");
        auto m = totalRe.match(secText);
        if (!m.hasMatch())
            m = totalRe.match(fullText);
        if (m.hasMatch()) {
            outPlan.minTotalCredits = m.captured(1).toDouble();
            outPlan.rawTotalText = m.captured(2).isEmpty()
                ? m.captured(1)
                : QString("%1～%2").arg(m.captured(1), m.captured(2));
        }
    }

    // 4. 提取大类要求（如 "1. 公共基础课程：45～51 学分"、"2. 专业必修课程：51 学分"）
    {
        static const QRegularExpression groupRe(
            "(?<![\\d.\\-－—–])(\\d+)\\s*[.．、]\\s*([^：:\\r\\n\\d]{2,22}?)(?:\\s*[：:]\\s*|\\s+)"
            "(\\d+(?:\\.\\d+)?)\\s*(?:[~～〜\\-－—–至]\\s*(\\d+(?:\\.\\d+)?))?\\s*(学分)");

        QSet<QString> seenGroups;
        auto it = groupRe.globalMatch(secText);
        while (it.hasNext()) {
            auto m = it.next();
            QString gCode = m.captured(1).trimmed();
            QString gName = m.captured(2).simplified();
            if (seenGroups.contains(gCode) || gName.isEmpty())
                continue;
            seenGroups.insert(gCode);

            CurriculumGroup g;
            g.code = gCode;
            g.name = gName;
            g.minCredits = m.captured(3).toDouble();
            g.rawReqText = m.captured(4).isEmpty()
                ? QString("%1 %2").arg(m.captured(3), m.captured(5))
                : QString("%1～%2 %3").arg(m.captured(3), m.captured(4), m.captured(5));
            outPlan.groups.push_back(g);
        }

        std::sort(outPlan.groups.begin(), outPlan.groups.end(), [](const CurriculumGroup &a, const CurriculumGroup &b) {
            return a.code.toInt() < b.code.toInt();
        });
    }

    // 5. 提取子类别要求（如 "1-1 大学英语：2～8 学分"、"1-3 ...：1 门"、"1-4 ...：32 学时"、"2-4 ...：1 门"）
    {
        static const QRegularExpression subCatRe(
            "(?<!\\d)(\\d+)\\s*[\\-－—–]\\s*(\\d+)(?!\\s*(?:学分|学时|门))\\s*"
            "((?:(?!\\d+\\s*[\\-－—–]\\s*\\d+)[^：:\\r\\n]){1,28}?)(?:\\s*[：:]\\s*|\\s+)"
            "(\\d+(?:\\.\\d+)?)\\s*(?:[~～〜\\-－—–至]\\s*(\\d+(?:\\.\\d+)?))?\\s*(学分|门|学时)");

        struct RawCat {
            int majorNum = 0;
            int minorNum = 0;
            CurriculumCategory cat;
        };
        QVector<RawCat> parsedCats;
        QSet<QString> seenIds;

        auto it = subCatRe.globalMatch(secText);
        while (it.hasNext()) {
            auto m = it.next();
            const int maj = m.captured(1).toInt();
            const int min = m.captured(2).toInt();
            const QString id = QString("%1-%2").arg(maj).arg(min);
            if (seenIds.contains(id))
                continue;

            QString rawTitle = m.captured(3).simplified();
            // 若同一行左侧合并单元格文字粘连（如 "51 学分 2-2 专业核心课" 已被前缀数字截断，额外清理残留前缀）
            static const QRegularExpression strayPrefixRe("^.*?(?:学分|学时|门)\\s+");
            rawTitle.remove(strayPrefixRe);
            rawTitle = rawTitle.trimmed();
            if (rawTitle.isEmpty())
                continue;

            seenIds.insert(id);
            CurriculumCategory cat;
            cat.id = id;
            cat.groupCode = QString::number(maj);
            cat.name = QString("%1 %2").arg(id, rawTitle);
            cat.minRequired = m.captured(4).toDouble();
            cat.unit = m.captured(6).trimmed();
            cat.rawReqText = m.captured(5).isEmpty()
                ? QString("%1 %2").arg(m.captured(4), cat.unit)
                : QString("%1～%2 %3").arg(m.captured(4), m.captured(5), cat.unit);

            parsedCats.push_back({maj, min, cat});
        }

        std::sort(parsedCats.begin(), parsedCats.end(), [](const RawCat &a, const RawCat &b) {
            if (a.majorNum != b.majorNum) return a.majorNum < b.majorNum;
            return a.minorNum < b.minorNum;
        });

        // 尝试从全文「1.2 通识教育课」小节提取通识四个系列的名称与各自最低学分（默认各 >= 2 学分）
        struct GenEdSeriesSpec {
            QString roman;
            QString title;
            double  minCr;
        };
        QVector<GenEdSeriesSpec> genEdSpecs = {
            {"Ⅰ", "人类文明及其传统", 2.0},
            {"Ⅱ", "现代社会及其问题", 2.0},
            {"Ⅲ", "艺术与人文",       2.0},
            {"Ⅳ", "数学、自然与技术", 2.0}
        };
        {
            const int geIdx = fullText.indexOf(QRegularExpression("1\\.2\\s*通识教育"));
            if (geIdx >= 0) {
                const QString geSec = fullText.mid(geIdx, 1000);
                const QStringList romanPatterns = {
                    "(?:Ⅰ|I(?![IⅤV]))",
                    "(?:Ⅱ|II(?![I]))",
                    "(?:Ⅲ|III)",
                    "(?:Ⅳ|IV)"
                };
                for (int s = 0; s < 4; ++s) {
                    QRegularExpression re(
                        QString("%1\\s*[.．、]\\s*([^\\d≥>\\r\\n]{2,18}?)\\s*(?:≥|>=|不少于)\\s*(\\d+(?:\\.\\d+)?)")
                            .arg(romanPatterns[s]));
                    auto m = re.match(geSec);
                    if (m.hasMatch()) {
                        QString t = m.captured(1).simplified();
                        if (!t.isEmpty())
                            genEdSpecs[s].title = t;
                        genEdSpecs[s].minCr = m.captured(2).toDouble();
                    }
                }
            }
        }

        for (const RawCat &rc : parsedCats) {
            // 若该项是「通识教育课」（如 1-8 通识教育课：12 学分），拆分为 Ⅰ~Ⅳ 四个子类别并记录通识总学分要求
            if (rc.cat.name.contains("通识教育") && rc.cat.unit == "学分") {
                outPlan.genEdMinTotal = rc.cat.minRequired;
                for (int s = 0; s < genEdSpecs.size(); ++s) {
                    CurriculumCategory sub;
                    sub.id            = QString("%1-%2").arg(rc.cat.id).arg(s + 1);
                    sub.groupCode     = rc.cat.groupCode;
                    sub.name          = QString("%1-%2 %3")
                                            .arg(rc.cat.id, genEdSpecs[s].roman, genEdSpecs[s].title);
                    sub.minRequired   = genEdSpecs[s].minCr;
                    sub.unit          = "学分";
                    sub.rawReqText    = QString("≥%1 学分（通识四类总计 ≥%2 学分）")
                                            .arg(genEdSpecs[s].minCr, 0, 'g', -1)
                                            .arg(outPlan.genEdMinTotal, 0, 'g', -1);
                    sub.isGenEdSeries = true;
                    outPlan.categories.push_back(sub);
                }
            } else {
                outPlan.categories.push_back(rc.cat);
            }
        }
    }

    // 兜底：若某培养方案只有大类 "1. xxx：xx 学分" 而没有 "1-1" 子类，则直接把大类作为可分配类别
    if (outPlan.categories.isEmpty() && !outPlan.groups.isEmpty()) {
        for (const CurriculumGroup &g : outPlan.groups) {
            CurriculumCategory cat;
            cat.id = g.code;
            cat.name = QString("%1. %2").arg(g.code, g.name);
            cat.minRequired = g.minCredits;
            cat.unit = "学分";
            cat.rawReqText = g.rawReqText;
            outPlan.categories.push_back(cat);
        }
        outPlan.groups.clear();
    }

    // 若未写出毕业总学分但提取到了各类别，按大类或子类学分下限求和兜底
    if (outPlan.minTotalCredits <= 0.0 && !outPlan.categories.isEmpty()) {
        double sum = 0.0;
        if (!outPlan.groups.isEmpty()) {
            for (const CurriculumGroup &g : outPlan.groups)
                sum += g.minCredits;
        } else {
            for (const CurriculumCategory &c : outPlan.categories)
                if (c.unit == "学分")
                    sum += c.minRequired;
        }
        outPlan.minTotalCredits = sum;
        if (sum > 0.0)
            outPlan.rawTotalText = QString::number(sum, 'g', -1);
    }

    if (outPlan.categories.isEmpty()) {
        errorMsg = L("未能从该 PDF 中识别出毕业学分要求表格（请确认上传的是包含「毕业要求」的文字版培养方案 PDF；您也可以手动添加类别）。",
                     "Could not find graduation credit categories in this PDF. Make sure it is a text-based curriculum PDF, or add categories manually.");
        return false;
    }

    return true;
}

bool CurriculumParser::parsePdfFile(const QString &filePath,
                                    CurriculumPlan &outPlan,
                                    QString &errorMsg,
                                    bool english)
{
    QString text = extractPdfText(filePath, errorMsg, english);
    if (text.isEmpty())
        return false;
    return parseFromText(text, outPlan, errorMsg, english);
}
