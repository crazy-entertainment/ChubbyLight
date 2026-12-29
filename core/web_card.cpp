#include "web_card.h"
#include <algorithm>
#include <charconv>
#include <map>

namespace web {
using namespace std;
using json = nlohmann::json;

// Both transports use only the checked IPv4 addresses and keep the DNS name for TLS.
bool public_address(const unsigned char *ip) {
    const int a = ip[0], b = ip[1], c = ip[2];
    return a > 0 && a < 224 && a != 10 && a != 127 && !(a == 100 && b >= 64 && b < 128)
        && !(a == 169 && b == 254) && !(a == 172 && b >= 16 && b <= 31)
        && !(a == 192 && (b == 0 || b == 168 || (b == 88 && c == 99)))
        && !(a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100)))
        && !(a == 203 && b == 0 && c == 113);
}

static string lower(string_view value) {
    string result(value);
    for (auto &c : result) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return result;
}

bool eligible(string_view url) {
    if (url.size() > 4096 || lower(url.substr(0, 8)) != "https://" ||
        any_of(url.begin(), url.end(), [](unsigned char c) { return c <= 32 || c == 127 || c == '\\'; })) return false;
    url.remove_prefix(8);
    const auto host = lower(url.substr(0, url.find_first_of("/?#")));
    const auto dot = host.rfind('.');
    if (host.size() > 253 || dot == string::npos || dot == 0 || dot + 2 >= host.size() ||
        host[dot+1] < 'a' || host[dot+1] > 'z' || host.find("..") != string::npos ||
        host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != string::npos) return false;
    for (auto suffix : {".local", ".localhost", ".internal", ".lan", ".home", ".arpa", ".onion", ".invalid", ".test"})
        if (host.ends_with(suffix)) return false;
    return true;
}

static string clean(string_view value, size_t limit) {
    string text;
    bool space = false;
    for (size_t i = 0; i < value.size() && text.size() < limit; ++i) {
        if (static_cast<unsigned char>(value[i]) <= 32) { space = !text.empty(); continue; }
        if (space) { text += ' '; space = false; }
        if (value[i] == '&') {
            const auto end = value.substr(i, 12).find(';');
            if (end != string::npos) {
                auto name = value.substr(i+1, end-1);
                if (name == "amp") text += '&';
                else if (name == "quot") text += '"';
                else if (name == "apos") text += '\'';
                else if (name == "lt") text += '<';
                else if (name == "gt") text += '>';
                else if (name == "nbsp") text += ' ';
                else if (name.starts_with("#")) {
                    name.remove_prefix(1);
                    const bool hex = name.starts_with("x") || name.starts_with("X");
                    if (hex) name.remove_prefix(1);
                    unsigned int cp = 0;
                    const auto parsed = from_chars(name.data(), name.data()+name.size(), cp, hex ? 16 : 10);
                    if (parsed.ec != errc{} || parsed.ptr != name.data()+name.size() || cp < 32 || cp > 0x10ffff ||
                        (cp >= 0xd800 && cp <= 0xdfff)) continue;
                    if (cp < 128) text += char(cp);
                    else {
                        if (cp >= 65536) text += char(0xf0 | (cp >> 18));
                        if (cp >= 2048) text += char((cp < 65536 ? 0xe0 : 0x80) | ((cp >> 12) & 63));
                        text += char((cp < 2048 ? 0xc0 : 0x80) | ((cp >> 6) & 63));
                        text += char(0x80 | (cp & 63));
                    }
                } else { text += '&'; continue; }
                i += end;
                continue;
            }
        }
        text += value[i];
    }
    return text;
}

// Read only the static head. No document, scripts, HTML rendering or secondary navigation.
json card(string_view url, string_view html) {
    if (!eligible(url)) return nullptr;
    html = html.substr(0, 192 * 1024);
    const auto folded = lower(html);
    const string_view tags(folded);
    constexpr auto spaces = " \r\n\t\f";
    map<string,string> fields;
    size_t pos = 0;
    while ((pos = tags.find('<', pos)) != string::npos) {
        if (tags.substr(pos).starts_with("<!--")) {
            pos = tags.find("-->", pos+4);
            if (pos == string::npos) break;
            pos += 3;
            continue;
        }
        const auto start = ++pos;
        if (pos < tags.size() && tags[pos] == '/') ++pos;
        pos = tags.find_first_of(" \r\n\t\f/>", pos);
        if (pos == string::npos) break;
        auto tag = tags.substr(start, pos-start);
        if (tag == "body" || tag == "/head") break;
        string key, value;
        while ((pos = tags.find_first_not_of(spaces, pos)) != string::npos && tags[pos] != '>') {
            const auto begin = pos;
            pos = tags.find_first_of(" \r\n\t\f=>", begin);
            if (pos == string::npos) break;
            const auto attr = tags.substr(begin, pos-begin);
            pos = tags.find_first_not_of(spaces, pos);
            if (pos == string::npos || tags[pos] != '=') continue;
            pos = tags.find_first_not_of(spaces, pos+1);
            if (pos == string::npos) break;
            const auto quote = tags[pos];
            const bool quoted = quote == '"' || quote == '\'';
            const auto first = pos + quoted;
            pos = quoted ? tags.find(quote, first) : tags.find_first_of(" \r\n\t\f>", first);
            if (pos == string::npos) break;
            if (attr == "name" || attr == "property") key = tags.substr(first, pos-first);
            if (attr == "content") value = html.substr(first, pos-first);
            pos += quoted;
        }
        if (pos == string::npos) break;
        ++pos;
        if (tag == "meta" && !key.empty() && !value.empty()) fields.try_emplace(key, value);
        if (tag == "title" || tag == "script" || tag == "style") {
            const auto end = tags.find("</" + string(tag) + ">", pos);
            if (end == string::npos) break;
            if (tag == "title") fields.try_emplace("title", html.substr(pos, end-pos));
            pos = end + tag.size() + 3;
        }
    }
    auto pick = [&](initializer_list<const char *> keys, size_t limit) {
        for (auto k : keys) {
            auto result = clean(fields[k], limit);
            if (!result.empty()) return result;
        }
        return string{};
    };
    auto title = pick({"og:title","twitter:title","title"}, 300);
    auto description = pick({"og:description","twitter:description","description"}, 500);
    if (description == title) description.clear();
    auto image = pick({"og:image:secure_url","og:image","og:image:url","twitter:image","twitter:image:src"}, 4096);
    url = url.substr(0, url.find_first_of("?#"));
    if (image.starts_with("//")) image = "https:" + image;
    else if (!image.empty() && image.find(':') == string::npos) {
        const auto origin = string(url.substr(0, url.find('/', 8)));
        const auto base = url.size() == origin.size() ? origin + "/" : string(url.substr(0, url.rfind('/')+1));
        image = (image.starts_with('/') ? origin : base) + image;
    }
    if (!eligible(image)) image.clear();
    if (title.empty() && description.empty() && image.empty()) return nullptr;
    return {{"title",title},{"description",description},{"image",image}};
}
}
