#pragma once

#include <string>

#include "core.h"

namespace fq {

// 内置 HTTP/HTTPS 客户端（BSD socket + OpenSSL），不依赖系统里的 curl/wget。
// 掌机系统很精简，很可能没有 curl，所以联网必须自带实现。
// extraHeaders 每个头以 "\r\n" 结尾（可以为空）。
// 失败时 err 会带上具体原因（dns / connect / tls / http）。
bool builtinFetch(const std::string& url, const std::string& extraHeaders, int timeoutSec,
                  HttpResult& out, std::string* err);

void httpSetCaFile(const std::string& path);

bool builtinDownload(const std::string& url, const std::string& savePath, int timeoutSec,
                     std::string* err);

// POST application/json（番茄 web 端进度回写等）
bool builtinPostJson(const std::string& url, const std::string& jsonBody,
                     const std::string& extraHeaders, int timeoutSec, HttpResult& out,
                     std::string* err);

// POST application/x-www-form-urlencoded（登录用）
bool builtinPostForm(const std::string& url, const std::string& formBody,
                     const std::string& extraHeaders, int timeoutSec, HttpResult& out,
                     std::string* err);

}  // namespace fq
