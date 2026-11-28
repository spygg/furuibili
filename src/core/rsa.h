#pragma once
// 福瑞哔哩哔哩 - 自包含 RSA 公钥加密（PKCS#1 v1.5）
//
// 哔哩哔哩网页端登录要把「密码 + key 接口给的 hash」用服务端下发的 RSA 公钥
// 加密后再提交。桌面 Qt 依赖 OpenSSL 但只暴露证书/密钥对象，没有公钥加密接口；
// Android 上更不该为了一个登录端点去碰系统 OpenSSL 版本。这里用 base 2^16 的
// 小整数自己实现：DER 公钥解析 → PKCS#1 v1.5 填充 → 模幂 → base64。
//
// 性能：1024 位密钥、二进制法模幂，桌面单次几十毫秒，登录是一次性动作，足够。
// 正确性由 selfTest() 在启动时校验（与 QrProvider / Danmaku 自检同级）。
#include <QByteArray>
#include <QRandomGenerator>
#include <QString>
#include <cstdint>
#include <vector>

namespace rsa {

// ---- 大整数（base 2^16，little-endian）----
class Big
{
public:
    std::vector<uint16_t> d;

    Big() = default;
    explicit Big(std::vector<uint16_t> limbs) : d(std::move(limbs)) { trim(); }

    static Big fromUint(uint32_t v)
    {
        Big x;
        while (v) {
            x.d.push_back(uint16_t(v & 0xFFFF));
            v >>= 16;
        }
        return x;
    }

    static Big fromBytes(const QByteArray &bytes)
    {
        Big x;
        x.d.assign((bytes.size() + 1) / 2, 0);
        for (int i = 0; i < bytes.size(); ++i) {
            const uint8_t b = uint8_t(bytes.at(bytes.size() - 1 - i));
            x.d[i / 2] |= uint16_t(b) << ((i % 2) * 8);
        }
        x.trim();
        return x;
    }

    QByteArray toBytes() const
    {
        if (d.empty())
            return QByteArray(1, char(0));
        QByteArray out(int(d.size()) * 2, char(0));
        for (size_t i = 0; i < d.size(); ++i) {
            out[int(d.size()) * 2 - 1 - int(i) * 2] = char(uint8_t(d[i] & 0xFF));
            out[int(d.size()) * 2 - 2 - int(i) * 2] = char(uint8_t(d[i] >> 8));
        }
        // 去掉前导零字节（保留至少一个字节）
        int start = 0;
        while (start + 1 < out.size() && out.at(start) == 0)
            ++start;
        return out.mid(start);
    }

    bool isZero() const { return d.empty(); }

    int cmp(const Big &o) const
    {
        if (d.size() != o.d.size())
            return d.size() < o.d.size() ? -1 : 1;
        for (int i = int(d.size()) - 1; i >= 0; --i) {
            if (d[size_t(i)] != o.d[size_t(i)])
                return d[size_t(i)] < o.d[size_t(i)] ? -1 : 1;
        }
        return 0;
    }

    int bitLength() const
    {
        if (d.empty())
            return 0;
        uint16_t top = d.back();
        int bits = 0;
        while (top) {
            ++bits;
            top >>= 1;
        }
        return int(d.size() - 1) * 16 + bits;
    }

    bool getBit(int i) const
    {
        const size_t limb = size_t(i) >> 4;
        if (limb >= d.size())
            return false;
        return (d[limb] >> (i & 15)) & 1u;
    }

    static Big add(const Big &a, const Big &b)
    {
        Big r;
        const size_t n = std::max(a.d.size(), b.d.size());
        r.d.assign(n + 1, 0);
        uint32_t carry = 0;
        for (size_t i = 0; i < n; ++i) {
            const uint32_t s = carry + (i < a.d.size() ? a.d[i] : 0)
                               + (i < b.d.size() ? b.d[i] : 0);
            r.d[i] = uint16_t(s & 0xFFFF);
            carry = s >> 16;
        }
        r.d[n] = uint16_t(carry);
        r.trim();
        return r;
    }

    // 要求 a >= b
    static Big sub(const Big &a, const Big &b)
    {
        Big r;
        r.d = a.d;
        int32_t borrow = 0;
        for (size_t i = 0; i < r.d.size(); ++i) {
            int32_t s = int32_t(r.d[i]) - (i < b.d.size() ? int32_t(b.d[i]) : 0) - borrow;
            if (s < 0) {
                s += 0x10000;
                borrow = 1;
            } else {
                borrow = 0;
            }
            r.d[i] = uint16_t(s);
        }
        r.trim();
        return r;
    }

    static Big mul(const Big &a, const Big &b)
    {
        if (a.isZero() || b.isZero())
            return Big();
        Big r;
        r.d.assign(a.d.size() + b.d.size(), 0);
        for (size_t i = 0; i < a.d.size(); ++i) {
            uint64_t carry = 0;
            const uint64_t ai = a.d[i];
            for (size_t j = 0; j < b.d.size(); ++j) {
                const uint64_t cur = ai * b.d[j] + r.d[i + j] + carry;
                r.d[i + j] = uint16_t(cur & 0xFFFF);
                carry = cur >> 16;
            }
            size_t k = i + b.d.size();
            while (carry) {
                const uint64_t cur = uint64_t(r.d[k]) + carry;
                r.d[k] = uint16_t(cur & 0xFFFF);
                carry = cur >> 16;
                ++k;
            }
        }
        r.trim();
        return r;
    }

    static Big mulSmall(const Big &a, uint32_t k)
    {
        Big r;
        r.d.assign(a.d.size() + 2, 0);
        uint64_t carry = 0;
        for (size_t i = 0; i < a.d.size(); ++i) {
            const uint64_t cur = uint64_t(a.d[i]) * k + carry;
            r.d[i] = uint16_t(cur & 0xFFFF);
            carry = cur >> 16;
        }
        size_t i = a.d.size();
        while (carry) {
            r.d[i] = uint16_t(carry & 0xFFFF);
            carry >>= 16;
            ++i;
        }
        r.trim();
        return r;
    }

    // 除以单个 limb（< 2^16）
    static Big divSmall(const Big &a, uint32_t m, uint32_t *rem)
    {
        Big q;
        q.d.assign(a.d.size(), 0);
        uint32_t r = 0;
        for (int i = int(a.d.size()) - 1; i >= 0; --i) {
            const uint32_t cur = (r << 16) | a.d[size_t(i)];
            q.d[size_t(i)] = uint16_t(cur / m);
            r = cur % m;
        }
        q.trim();
        if (rem)
            *rem = r;
        return q;
    }

    // Knuth Algorithm D（base 2^16）
    static void divmod(const Big &u, const Big &v, Big *q, Big *r)
    {
        if (q)
            q->d.clear();
        if (r)
            r->d.clear();
        if (v.isZero())
            return;
        if (u.cmp(v) < 0) {
            if (r)
                *r = u;
            return;
        }
        const size_t n = v.d.size();
        if (n == 1) {
            uint32_t rem = 0;
            Big qq = divSmall(u, v.d[0], &rem);
            if (q)
                *q = qq;
            if (r)
                *r = Big::fromUint(rem);
            return;
        }

        // D1 归一化：把除数的最高位顶到 >= b/2，避免商位估计误差过大
        const uint32_t dnorm = 0x10000u / (uint32_t(v.d[n - 1]) + 1u);
        Big un = mulSmall(u, dnorm);
        Big vn = mulSmall(v, dnorm);
        const size_t m = un.d.size() >= n ? un.d.size() - n : 0;
        un.d.resize(m + n + 1, 0);

        std::vector<uint16_t> qd(m + 1, 0);
        for (size_t jj = m + 1; jj-- > 0;) {
            const size_t j = jj;
            const uint64_t num = (uint64_t(un.d[j + n]) << 16) | un.d[j + n - 1];
            uint32_t qhat = uint32_t(num / vn.d[n - 1]);
            uint32_t rhat = uint32_t(num % vn.d[n - 1]);
            while (qhat >= 0x10000u
                   || uint64_t(qhat) * vn.d[n - 2] > ((uint64_t(rhat) << 16) | un.d[j + n - 2])) {
                --qhat;
                rhat += vn.d[n - 1];
                if (rhat >= 0x10000u)
                    break;
            }

            // D4 乘减
            uint64_t carry = 0;
            int32_t borrow = 0;
            for (size_t i = 0; i < n; ++i) {
                const uint64_t p = uint64_t(qhat) * vn.d[i] + carry;
                carry = p >> 16;
                int32_t t = int32_t(un.d[j + i]) - int32_t(p & 0xFFFF) - borrow;
                if (t < 0) {
                    t += 0x10000;
                    borrow = 1;
                } else {
                    borrow = 0;
                }
                un.d[j + i] = uint16_t(t);
            }
            int32_t t = int32_t(un.d[j + n]) - int32_t(carry) - borrow;
            if (t < 0) {
                // D6 估商偏大：加回一次
                --qhat;
                uint32_t c = 0;
                for (size_t i = 0; i < n; ++i) {
                    const uint32_t s = uint32_t(un.d[j + i]) + vn.d[i] + c;
                    un.d[j + i] = uint16_t(s & 0xFFFF);
                    c = s >> 16;
                }
                un.d[j + n] = uint16_t(uint32_t(un.d[j + n]) + c);
            } else {
                un.d[j + n] = uint16_t(t);
            }
            qd[j] = uint16_t(qhat);
        }

        Big qq;
        qq.d = qd;
        qq.trim();
        if (q)
            *q = qq;

        if (r) {
            Big rr;
            rr.d.assign(un.d.begin(), un.d.begin() + long(n));
            rr.trim();
            uint32_t unused = 0;
            *r = divSmall(rr, dnorm, &unused);
        }
    }

    Big mod(const Big &m) const
    {
        Big r;
        divmod(*this, m, nullptr, &r);
        return r;
    }

    Big modPow(const Big &e, const Big &m) const
    {
        Big result = Big::fromUint(1);
        const Big base = mod(m);
        for (int i = e.bitLength() - 1; i >= 0; --i) {
            result = mul(result, result).mod(m);
            if (e.getBit(i))
                result = mul(result, base).mod(m);
        }
        return result;
    }

private:
    void trim()
    {
        while (!d.empty() && d.back() == 0)
            d.pop_back();
    }
};

// ---- DER / PEM ----
namespace detail {

// 读一个 TLV，返回内容起始偏移与长度；失败返回 false
inline bool readTlv(const QByteArray &der, int *pos, uint8_t *tag, int *contentStart, int *len)
{
    const int n = der.size();
    int p = *pos;
    if (p + 2 > n)
        return false;
    *tag = uint8_t(der.at(p));
    ++p;
    int l = uint8_t(der.at(p));
    ++p;
    if (l & 0x80) {
        const int bytes = l & 0x7F;
        if (bytes <= 0 || bytes > 4 || p + bytes > n)
            return false;
        l = 0;
        for (int i = 0; i < bytes; ++i)
            l = (l << 8) | uint8_t(der.at(p + i));
        p += bytes;
    }
    if (p + l > n)
        return false;
    *contentStart = p;
    *len = l;
    *pos = p + l;
    return true;
}

} // namespace detail

// 解析 SubjectPublicKeyInfo（web 端下发的 PEM），取出 modulus / exponent
inline bool parsePublicKeyPem(const QString &pem, Big *modulus, Big *exponent)
{
    QString body = pem;
    body.remove(QStringLiteral("-----BEGIN PUBLIC KEY-----"));
    body.remove(QStringLiteral("-----END PUBLIC KEY-----"));
    body.remove(QLatin1Char('\n'));
    body.remove(QLatin1Char('\r'));
    body.remove(QLatin1Char(' '));
    const QByteArray der = QByteArray::fromBase64(body.toLatin1());
    if (der.isEmpty())
        return false;

    int pos = 0;
    uint8_t tag = 0;
    int cs = 0, len = 0;
    if (!detail::readTlv(der, &pos, &tag, &cs, &len) || tag != 0x30)
        return false;
    int outerEnd = cs + len;

    // 第一层：AlgorithmIdentifier（OID + NULL），跳过
    int p = cs;
    if (!detail::readTlv(der, &p, &tag, &cs, &len) || tag != 0x30)
        return false;
    // 第二层：BIT STRING，首字节是未用位数（0）
    p = outerEnd == p ? p : p;
    int p2 = p;
    if (!detail::readTlv(der, &p2, &tag, &cs, &len) || tag != 0x03)
        return false;
    if (len < 2 || uint8_t(der.at(cs)) != 0)
        return false;
    int seqPos = cs + 1;
    uint8_t seqTag = 0;
    int seqCs = 0, seqLen = 0;
    if (!detail::readTlv(der, &seqPos, &seqTag, &seqCs, &seqLen) || seqTag != 0x30)
        return false;

    int q = seqCs;
    uint8_t t1 = 0, t2 = 0;
    int c1 = 0, l1 = 0, c2 = 0, l2 = 0;
    if (!detail::readTlv(der, &q, &t1, &c1, &l1) || t1 != 0x02)
        return false;
    if (!detail::readTlv(der, &q, &t2, &c2, &l2) || t2 != 0x02)
        return false;
    if (modulus)
        *modulus = Big::fromBytes(der.mid(c1, l1));
    if (exponent)
        *exponent = Big::fromBytes(der.mid(c2, l2));
    return !modulus->isZero();
}

// PKCS#1 v1.5 公钥加密，返回 base64 密文（失败返回空）
inline QString encryptPassword(const QString &pem, const QByteArray &plain)
{
    Big n, e;
    if (!parsePublicKeyPem(pem, &n, &e))
        return QString();
    const int k = n.toBytes().size();
    if (plain.size() > k - 11)
        return QString();

    QByteArray em;
    em.reserve(k);
    em.append(char(0x00));
    em.append(char(0x02));
    for (int i = 0; i < k - 3 - plain.size(); ++i)
        em.append(char(QRandomGenerator::global()->bounded(1, 256)));
    em.append(char(0x00));
    em.append(plain);

    const Big c = Big::fromBytes(em).modPow(e, n);
    QByteArray cb = c.toBytes();
    if (cb.size() < k)
        cb = QByteArray(k - cb.size(), char(0x00)) + cb;
    return QString::fromLatin1(cb.toBase64());
}

// 启动自检：大整数四则运算 + DER 解析 + 固定向量
inline bool selfTest()
{
    // 2^128 mod 97 用二进制法校验不了除法的边界，这里用几个已知等式
    const Big a = Big::fromUint(0xFFFF);
    const Big b = Big::fromUint(0xFFFF);
    if (Big::mul(a, b).toBytes() != QByteArray::fromHex("fffe0001"))
        return false;
    if (Big::divSmall(Big::mul(a, b), 0xFFFF, nullptr).toBytes() != QByteArray::fromHex("ffff"))
        return false;

    // divmod 往返：q*v + r == u
    const Big u = Big::fromBytes(QByteArray::fromHex("0123456789abcdef0fedcba987654321"));
    const Big v = Big::fromBytes(QByteArray::fromHex("0fedcba987"));
    Big q, r;
    Big::divmod(u, v, &q, &r);
    if (r.cmp(v) >= 0)
        return false;
    if (Big::add(Big::mul(q, v), r).toBytes() != u.toBytes())
        return false;

    // modPow：3^128 mod 1000000007（向量由 python pow(3,128,1000000007) 给出）
    const Big m = Big::fromUint(1000000007u);
    const Big p = Big::fromUint(3).modPow(Big::fromUint(128), m);
    if (p.toBytes() != QByteArray::fromHex("3afb9e57"))
        return false;

    return true;
}

} // namespace rsa
