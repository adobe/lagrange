/*
 * Copyright 2026 Adobe. All rights reserved.
 * This file is licensed to you under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. You may obtain a copy
 * of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software distributed under
 * the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
 * OF ANY KIND, either express or implied. See the License for the specific language
 * governing permissions and limitations under the License.
 */
#pragma once

#include <lagrange/Logger.h>
#include <lagrange/fs/filesystem.h>
#include <lagrange/utils/Error.h>
#include <lagrange/utils/fmt/format.h>
#include <lagrange/utils/safe_cast.h>
#include <lagrange/utils/span.h>

#include <tiny_gltf_v3.h>

#include <exception>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace lagrange::io {

inline std::string gltf_string(tg3_str text)
{
    return text.data ? std::string(text.data, text.len) : std::string();
}

template <typename T, typename Count>
span<const T> gltf_span(const T* data, Count count)
{
    return {data, static_cast<size_t>(count)};
}

inline void check_gltf_errors(tg3_error_code code, const tinygltf3::ErrorStack& errors)
{
    std::string message;
    for (uint32_t i = 0; i < errors.count(); ++i) {
        const auto* error = errors.entry(i);
        if (error->severity == TG3_SEVERITY_WARNING) {
            logger().warn("{}", error->message);
        } else if (error->severity == TG3_SEVERITY_ERROR) {
            if (!message.empty()) message += '\n';
            message += error->message;
        }
    }
    if (code != TG3_OK || errors.has_error()) {
        throw Error(message.empty() ? "glTF operation failed" : message);
    }
}

inline std::vector<uint8_t> read_binary_file(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = static_cast<std::streamoff>(input.tellg());
    if (!input || size < 0) throw Error(format("Unable to open file: {}", path.string()));
    std::vector<uint8_t> data(safe_cast<size_t>(size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(data.data()), safe_cast<std::streamsize>(data.size()));
    if (!input) throw Error(format("Unable to read file: {}", path.string()));
    return data;
}

// UTF-8 path conversions that compile in C++17 and C++20, where u8string() uses char8_t.
inline std::string to_utf8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

inline fs::path from_utf8(std::string_view text)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(text.begin(), text.end()));
#else
    return fs::u8path(text.begin(), text.end());
#endif
}

inline fs::path decode_gltf_uri(std::string_view uri)
{
    auto hex_digit = [&](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        throw Error(format("Invalid escape sequence in glTF URI: {}", uri));
    };
    std::string decoded;
    decoded.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i) {
        char c = uri[i];
        if (c == '%') {
            if (i + 2 >= uri.size())
                throw Error(format("Invalid escape sequence in glTF URI: {}", uri));
            c = static_cast<char>(hex_digit(uri[i + 1]) * 16 + hex_digit(uri[i + 2]));
            i += 2;
        }
        if (c == '\0') throw Error(format("Invalid glTF URI: {}", uri));
        decoded.push_back(c);
    }
    auto path = from_utf8(decoded);
    if (path.has_root_path()) throw Error(format("Absolute glTF URIs are not allowed: {}", uri));
    int depth = 0;
    for (const auto& part : path) {
        if (part == "..") {
            if (--depth < 0) {
                throw Error(format("glTF URIs cannot leave their directory: {}", uri));
            }
        } else if (!part.empty() && part != ".") {
            ++depth;
        }
    }
    return path;
}

inline std::string encode_gltf_uri(std::string_view path)
{
    constexpr std::string_view hex = "0123456789ABCDEF";
    constexpr std::string_view unreserved = "-._~/";
    std::string uri;
    uri.reserve(path.size());
    for (const char c : path) {
        const auto u = static_cast<unsigned char>(c);
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') ||
            unreserved.find(c) != std::string_view::npos) {
            uri.push_back(c);
        } else {
            uri.push_back('%');
            uri.push_back(hex[u >> 4]);
            uri.push_back(hex[u & 15]);
        }
    }
    return uri;
}

inline std::vector<uint8_t>
read_gltf_image(const tg3_model& model, const tg3_image& image, const fs::path& base_dir)
{
    if (image.buffer_view >= 0) {
        const auto& view = model.buffer_views[image.buffer_view];
        const auto& buffer = model.buffers[view.buffer].data;
        if (view.byte_offset > buffer.count || view.byte_length > buffer.count - view.byte_offset) {
            throw Error("glTF image buffer view exceeds its buffer");
        }
        const auto* begin = buffer.data + view.byte_offset;
        return {begin, begin + view.byte_length};
    }
    const auto uri = gltf_string(image.uri);
    if (!tg3_is_data_uri(image.uri.data, image.uri.len)) {
        return read_binary_file(base_dir / decode_gltf_uri(uri));
    }
    const auto comma = uri.find(',');
    if (comma == std::string::npos || uri.substr(0, comma).find(";base64") == std::string::npos) {
        throw Error("Unsupported glTF image data URI");
    }
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> bytes;
    bytes.reserve((uri.size() - comma) / 4 * 3);
    uint32_t value = 0;
    int bits = 0;
    for (size_t i = comma + 1; i < uri.size() && uri[i] != '='; ++i) {
        const auto digit = alphabet.find(uri[i]);
        if (digit == std::string_view::npos) throw Error("Invalid base64 glTF image");
        value = (value << 6) | static_cast<uint32_t>(digit);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<uint8_t>(value >> bits));
        }
    }
    return bytes;
}

inline tinygltf3::Model parse_gltf(span<const uint8_t> data, const fs::path& base_dir)
{
    struct FileReader
    {
        fs::path base_dir;
        std::string error;
        std::map<const uint8_t*, std::vector<uint8_t>> files;

        static int32_t read(
            uint8_t** out_data,
            uint64_t* out_size,
            const char* uri,
            uint32_t uri_len,
            void* user_data) noexcept
        {
            auto& self = *static_cast<FileReader*>(user_data);
            try {
                auto bytes = read_binary_file(self.base_dir / decode_gltf_uri({uri, uri_len}));
                *out_data = bytes.data();
                *out_size = bytes.size();
                self.files.emplace(bytes.data(), std::move(bytes));
                return 1;
            } catch (const std::exception& e) {
                self.error = e.what();
                return 0;
            }
        }

        static void free(uint8_t* data, uint64_t, void* user_data) noexcept
        {
            static_cast<FileReader*>(user_data)->files.erase(data);
        }
    };
    FileReader reader{base_dir, {}, {}};

    tg3_parse_options options;
    tg3_parse_options_init(&options);
    options.memory.memory_budget = std::numeric_limits<size_t>::max();
    options.fs.read_file = &FileReader::read;
    options.fs.free_file = &FileReader::free;
    options.fs.user_data = &reader;

    tinygltf3::Model model;
    tinygltf3::ErrorStack errors;
    const auto code = tinygltf3::parse(model, errors, data.data(), data.size(), "", &options);
    if (!reader.error.empty()) throw Error(reader.error);
    check_gltf_errors(code, errors);
    for (uint32_t i = 0; i < model->buffers_count; ++i) {
        const auto& buffer = model->buffers[i];
        if (buffer.data.count < buffer.byte_length) {
            throw Error(format("glTF buffer {} is missing data", i));
        }
    }
    return model;
}

} // namespace lagrange::io
