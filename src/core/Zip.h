// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ZIP archives without a library: the backup of a project (Session::backupProject) and opening such a backup again. Writing uses "stored" for
// audio that does not shrink and Deflate (LZ77 with the fixed Huffman code) for the rest; reading handles every Deflate stream (stored, fixed
// and dynamic Huffman), so that archives made by other programs can be opened too. Names are UTF-8. No ZIP64 (a file or archive of 4 GiB
// or more is refused), no encryption.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace core {

struct ZipSource {
    std::string name;       ///< name inside the archive, '/' separated, for example "MySong/Audio/take_1.wav"
    std::string diskPath;   ///< the file to put there
};

struct ZipEntry {
    std::string name;
    std::uint64_t size = 0, packed = 0;
    std::uint32_t crc = 0;
    bool directory = false;
};

std::uint32_t crc32(const void* data, std::size_t size, std::uint32_t previous = 0);

/// A raw Deflate stream (no zlib header) of the data.
std::vector<std::uint8_t> deflateRaw(const std::uint8_t* data, std::size_t size);
/// Decodes a raw Deflate stream; 'expected' is the size it must have (0: unknown). False on a damaged stream.
bool inflateRaw(const std::uint8_t* data, std::size_t size, std::size_t expected, std::vector<std::uint8_t>& out);

bool zipCreate(const std::string& zipPath, const std::vector<ZipSource>& files, std::string* error = nullptr);
bool zipList(const std::string& zipPath, std::vector<ZipEntry>& entries, std::string* error = nullptr);
/// Unpacks everything below 'destDir'. A name that would leave 'destDir' ("../x", "/x", "C:\x") is refused (the archive is damaged or hostile),
/// as is a file whose checksum does not match.
bool zipExtract(const std::string& zipPath, const std::string& destDir, std::string* error = nullptr);

}  // namespace core
