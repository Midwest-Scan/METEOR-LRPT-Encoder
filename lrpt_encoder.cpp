#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>

extern "C" {
#include <jpeglib.h>
#include "correct/reed-solomon.h"
}

// -----------------------------------------------------------------------------
// Reed–Solomon
// -----------------------------------------------------------------------------
namespace RS {
    static correct_reed_solomon* g_rs223 = nullptr;

    static inline void init() {
        if (!g_rs223) {
            // CCSDS primitive polynomial (0x187), FCR=112, PRIM=11, NROOTS=32
            g_rs223 = correct_reed_solomon_create(correct_rs_primitive_polynomial_ccsds, 112, 11, 32);
            if (!g_rs223) throw std::runtime_error("RS init failed");
        }
    }

    static inline void destroy() {
        if (g_rs223) {
            correct_reed_solomon_destroy(g_rs223);
            g_rs223 = nullptr;
        }
    }
}

// -----------------------------------------------------------------------------
// Utility
// -----------------------------------------------------------------------------
static inline void fatal(const std::string& msg) {
    throw std::runtime_error(msg);
}

static inline void append_be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

static inline std::vector<uint8_t> destuff_ff00(const std::vector<uint8_t>& in) {
    std::vector<uint8_t> out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const uint8_t b = in[i];
        out.push_back(b);
        if (b == 0xFF && i + 1 < in.size() && in[i + 1] == 0x00)
            ++i; // skip stuffed 0x00
    }
    return out;
}

static inline void write_rs(uint8_t* frame) {
    RS::init();

    const uint8_t* B = &frame[4]; // 892-byte info field
    for (int c = 0; c < 4; ++c) {
        uint8_t cw[255];

        // de-interleave info bytes
        for (int i = 0; i < 223; ++i)
            cw[i] = B[i * 4 + c];

        const auto enc = correct_reed_solomon_encode(RS::g_rs223, cw, 223, cw);
        if (enc < 0) fatal("RS encode failed");

        // interleave parity
        for (int p = 0; p < 32; ++p)
            frame[896 + p * 4 + c] = cw[223 + p];
    }
}

// -----------------------------------------------------------------------------
// LRPT layout / constants
// -----------------------------------------------------------------------------
namespace LRPT {
    constexpr int WIDTH = 1568;              // pixels
    constexpr int MCUS_PER_LINE = WIDTH / 8; // 196
    constexpr int MCUS_PER_SEGMENT = 14;     // per packet
    constexpr int SEGMENTS_PER_STRIP = MCUS_PER_LINE / MCUS_PER_SEGMENT; // 14

    // CADU/AOS sizes
    constexpr size_t CADU_BYTES = 1024;
    constexpr size_t ASM_BYTES = 4;    // 1A CF FC 1D
    constexpr size_t HEADER_BYTES = ASM_BYTES + 10; // before MPDU
    constexpr size_t MPDU_BYTES = 882; // payload per frame

    // APIDs
    enum : uint16_t {
        APID_CH1 = 64, APID_CH2 = 65, APID_CH3 = 66,
        APID_CH4 = 67, APID_CH5 = 68, APID_CH6 = 69,
        APID_SVC = 70
    };
}

// -----------------------------------------------------------------------------
// CLI config
// -----------------------------------------------------------------------------
struct AppConfig {
    std::map<uint16_t, std::string> channelFiles; // 3 of 6 APIDs
    int quality = 90;                             // 20..100
    enum class Mode { CADU, TX };
    Mode mode = Mode::CADU;
    std::string output = "output.cadu";
    bool user_set_output = false;
    bool verbose = false;

    bool parse(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "-h" || a == "--help") { print_help(); return false; }
            if (a == "-v" || a == "--verbose") { verbose = true; continue; }

            auto need_val = [&]() -> std::string {
                if (i + 1 >= argc) fatal("Missing value after " + a);
                return std::string(argv[++i]);
            };

            if      (a == "--ch1") channelFiles[LRPT::APID_CH1] = need_val();
            else if (a == "--ch2") channelFiles[LRPT::APID_CH2] = need_val();
            else if (a == "--ch3") channelFiles[LRPT::APID_CH3] = need_val();
            else if (a == "--ch4") channelFiles[LRPT::APID_CH4] = need_val();
            else if (a == "--ch5") channelFiles[LRPT::APID_CH5] = need_val();
            else if (a == "--ch6") channelFiles[LRPT::APID_CH6] = need_val();
            else if (a == "-q" || a == "--quality") {
                quality = std::stoi(need_val());
                if (quality < 20 || quality > 100) fatal("Quality must be 20..100");
            }
            else if (a == "-o" || a == "--output") {
                output = need_val();
                user_set_output = true;
            }
            else if (a == "--mode") {
                const std::string v = need_val();
                if (v == "cadu") mode = Mode::CADU;
                else if (v == "tx") mode = Mode::TX;
                else fatal("Unknown mode: " + v + " (use 'cadu' or 'tx')");
            }
            else fatal(std::string("Unknown option: ") + a);
        }

        if (channelFiles.size() != 3) {
            std::cerr << "Error: exactly three channels must be specified\n";
            print_help();
            return false;
        }

        // Ensure inputs are readable
        for (auto& kv : channelFiles) {
            std::ifstream test(kv.second, std::ios::binary);
            if (!test.good()) fatal("Cannot open input: " + kv.second);
        }
        if (!user_set_output && mode == Mode::TX) output = "output.bin";
        return true;
    }

    static void print_help() {
        std::cout << "METEOR M2-x LRPT Encoder\n\n";
        std::cout << "Usage: lrpt_encoder [OPTIONS]\n\n";
        std::cout << "Channel inputs (exactly three required):\n";
        std::cout << "  --ch1 FILE    (APID 64)\n";
        std::cout << "  --ch2 FILE    (APID 65)\n";
        std::cout << "  --ch3 FILE    (APID 66)\n";
        std::cout << "  --ch4 FILE    (APID 67)\n";
        std::cout << "  --ch5 FILE    (APID 68)\n";
        std::cout << "  --ch6 FILE    (APID 69)\n";
        std::cout << "Other options:\n";
        std::cout << "  -q, --quality N        JPEG quality 20..100 (default 90)\n";
        std::cout << "  -o, --output FILE      Output path (default: output.cadu; in --mode=tx => output.bin)\n";
        std::cout << "      --mode cadu|tx     cadu = plain CADUs (no PRBS/NRZ-M) [default]\n";
        std::cout << "                         tx   = apply CCSDS PRBS per frame, then NRZ-M, to make a modulator-ready stream\n";
        std::cout << "  -v, --verbose          Verbose logging\n\n";
        std::cout << "Requirements:\n";
        std::cout << "All three images must be identical size, width = 1568 px, height multiple of 8.\n";
    }
};

// -----------------------------------------------------------------------------
// Image holder and loader
// -----------------------------------------------------------------------------
struct Image {
    int w = 0, h = 0, ch = 0;
    std::vector<uint8_t> data;
};

static Image load_png(const std::string& path) {
    int w, h, n;
    stbi_uc* p = stbi_load(path.c_str(), &w, &h, &n, 1);
    if (!p) fatal("Failed to load PNG: " + path);

    Image img;
    img.w = w; img.h = h; img.ch = 1;
    img.data.assign(p, p + static_cast<size_t>(w) * h);
    stbi_image_free(p);

    if (img.w != LRPT::WIDTH) fatal("Image width must be exactly " + std::to_string(LRPT::WIDTH) + ": " + path);
    if ((img.w % 8) || (img.h % 8)) fatal("Image dimensions must be multiples of 8: " + path);
    return img;
}

// -----------------------------------------------------------------------------
// JPEG encode
// -----------------------------------------------------------------------------
static std::vector<uint8_t> jpeg_encode(const Image& img, int quality) {
    std::vector<uint8_t> out;

    jpeg_compress_struct cinfo{};
    jpeg_error_mgr jerr{};
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);

    unsigned char* mem = nullptr; unsigned long mem_size = 0;
    jpeg_mem_dest(&cinfo, &mem, &mem_size);

    cinfo.image_width = img.w;
    cinfo.image_height = img.h;
    cinfo.input_components = 1;
    cinfo.in_color_space = JCS_GRAYSCALE;

    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    cinfo.optimize_coding = FALSE;
    cinfo.restart_interval = LRPT::MCUS_PER_SEGMENT;
    cinfo.dct_method = JDCT_ISLOW;

    jpeg_start_compress(&cinfo, TRUE);

    JSAMPROW row_pointer[1];
    const uint8_t* base = img.data.data();
    while (cinfo.next_scanline < cinfo.image_height) {
        row_pointer[0] = (JSAMPROW)(base + static_cast<size_t>(cinfo.next_scanline) * img.w);
        jpeg_write_scanlines(&cinfo, row_pointer, 1);
    }

    jpeg_finish_compress(&cinfo);
    out.assign(mem, mem + mem_size);
    jpeg_destroy_compress(&cinfo);
    free(mem);
    return out;
}

// -----------------------------------------------------------------------------
// Split JPEG entropy at RST markers
// -----------------------------------------------------------------------------
struct EntropyChunks {
    std::vector<std::vector<uint8_t>> chunks; // one per 14-MCU interval
};

static EntropyChunks split_entropy(const std::vector<uint8_t>& jpg) {
    EntropyChunks ec; size_t n = jpg.size();
    constexpr size_t NPOS = static_cast<size_t>(-1);

    auto find_marker = [&](uint8_t m1, uint8_t m2) -> size_t {
        for (size_t k = 0; k + 1 < n; ++k)
            if (jpg[k] == m1 && jpg[k + 1] == m2) return k;
        return NPOS;
    };

    size_t sos = find_marker(0xFF, 0xDA);
    if (sos == NPOS) fatal("JPEG has no SOS");
    if (sos + 4 > n) fatal("Truncated SOS");

    uint16_t sos_len = static_cast<uint16_t>((jpg[sos + 2] << 8) | jpg[sos + 3]);
    size_t entropy_start = sos + 2 + sos_len;
    if (entropy_start >= n) fatal("Bad SOS length");

    size_t cursor = entropy_start;
    size_t chunk_start = cursor;
    while (cursor + 1 < n) {
        if (jpg[cursor] != 0xFF) { ++cursor; continue; }
        const uint8_t b = jpg[cursor + 1];
        if (b == 0x00) { cursor += 2; continue; } // stuffed FF 00

        if (b >= 0xD0 && b <= 0xD7) { // RSTn
            if (cursor > chunk_start)
                ec.chunks.emplace_back(jpg.begin() + chunk_start, jpg.begin() + cursor);
            else
                ec.chunks.emplace_back();
            cursor += 2;
            chunk_start = cursor;
            continue;
        }

        if (b == 0xD9) {
            if (cursor > chunk_start)
                ec.chunks.emplace_back(jpg.begin() + chunk_start, jpg.begin() + cursor);
            break;
        }

        if (cursor > chunk_start)
            ec.chunks.emplace_back(jpg.begin() + chunk_start, jpg.begin() + cursor);
        break;
    }

    if (ec.chunks.empty()) fatal("No entropy chunks found");
    return ec;
}

// -----------------------------------------------------------------------------
// CCSDS Space Packets
// -----------------------------------------------------------------------------
static inline uint16_t primary_word_for_apid(uint16_t apid) { // sec hdr flag = 1
    return static_cast<uint16_t>(0x0800u | (apid & 0x07FFu));
}

static inline uint16_t primary_word_no_sechdr(uint16_t apid) { // sec hdr flag = 0
    return static_cast<uint16_t>(0x0000u | (apid & 0x07FFu));
}

// Global 14-bit sequence counter
static uint16_t g_seq14 = 0;
static inline uint16_t take_seq() {
    uint16_t s = (g_seq14 & 0x3FFF);
    g_seq14 = static_cast<uint16_t>((g_seq14 + 1) & 0x3FFF);
    return s;
}

// gf: 1=FIRST, 0=CONT, 2=LAST, 3=STANDALONE
static void make_space_packet(std::vector<uint8_t>& out,
    uint16_t apid, uint8_t gf, uint16_t seq14,
    const std::vector<uint8_t>& entropy_clean,
    uint8_t mcu_for_meta,
    uint8_t quality_byte) {
    size_t meta_len = 14;
    size_t payload_len = meta_len + entropy_clean.size();
    if (payload_len > 65536) fatal("Packet payload too large");
    uint16_t pdl = payload_len ? static_cast<uint16_t>(payload_len - 1) : 0;

    const uint16_t pw = primary_word_for_apid(apid);
    uint16_t seqw = static_cast<uint16_t>((static_cast<uint16_t>(gf) << 14) | (seq14 & 0x3FFF));

    ////////////////////////////////
    // Primary header
    append_be16(out, pw);
    append_be16(out, seqw);
    append_be16(out, pdl);

    ////////////////////////////////
    // Secondary header
    out.insert(out.end(), 8, 0x00); // Timestamp
    out.push_back(mcu_for_meta);    // MCU index
    append_be16(out, 0x0000);       // Scan header

    // Segment header (quality)
    out.push_back(0xFF);
    out.push_back(0xF0);
    out.push_back(quality_byte);

    ////////////////////////////////
    // JPEG entropy payload
    out.insert(out.end(), entropy_clean.begin(), entropy_clean.end());
}

static void make_service_packet(std::vector<uint8_t>& out) {
    const uint16_t pw = primary_word_no_sechdr(LRPT::APID_SVC);
    uint16_t seqw = static_cast<uint16_t>((3u << 14) | take_seq());
    uint16_t pdl = 0;

    append_be16(out, pw);
    append_be16(out, seqw);
    append_be16(out, pdl);
    out.push_back(0x00);
}

// -----------------------------------------------------------------------------
// AOS packer
// -----------------------------------------------------------------------------
struct AOS_Packer {
    std::ofstream& fout;
    std::string out_name;
    uint32_t mcfc = 0;          // 24‑bit counter
    bool tx_mode = false;
    uint8_t nrzm_prev = 0;

    std::vector<uint8_t> frame; // 1024 bytes
    size_t mpdu_pos = 0;        // bytes written into MPDU
    int first_header_pos = -1;  // -1 => no header starts in this frame

    // CCSDS byte-level PN
    static constexpr uint8_t CCSDS_PN[255] = {
        0xff, 0x48, 0x0e, 0xc0, 0x9a, 0x0d, 0x70, 0xbc, 0x8e, 0x2c, 0x93, 0xad, 0xa7, 0xb7, 0x46, 0xce,
        0x5a, 0x97, 0x7d, 0xcc, 0x32, 0xa2, 0xbf, 0x3e, 0x0a, 0x10, 0xf1, 0x88, 0x94, 0xcd, 0xea, 0xb1,
        0xfe, 0x90, 0x1d, 0x81, 0x34, 0x1a, 0xe1, 0x79, 0x1c, 0x59, 0x27, 0x5b, 0x4f, 0x6e, 0x8d, 0x9c,
        0xb5, 0x2e, 0xfb, 0x98, 0x65, 0x45, 0x7e, 0x7c, 0x14, 0x21, 0xe3, 0x11, 0x29, 0x9b, 0xd5, 0x63,
        0xfd, 0x20, 0x3b, 0x02, 0x68, 0x35, 0xc2, 0xf2, 0x38, 0xb2, 0x4e, 0xb6, 0x9e, 0xdd, 0x1b, 0x39,
        0x6a, 0x5d, 0xf7, 0x30, 0xca, 0x8a, 0xfc, 0xf8, 0x28, 0x43, 0xc6, 0x22, 0x53, 0x37, 0xaa, 0xc7,
        0xfa, 0x40, 0x76, 0x04, 0xd0, 0x6b, 0x85, 0xe4, 0x71, 0x64, 0x9d, 0x6d, 0x3d, 0xba, 0x36, 0x72,
        0xd4, 0xbb, 0xee, 0x61, 0x95, 0x15, 0xf9, 0xf0, 0x50, 0x87, 0x8c, 0x44, 0xa6, 0x6f, 0x55, 0x8f,
        0xf4, 0x80, 0xec, 0x09, 0xa0, 0xd7, 0x0b, 0xc8, 0xe2, 0xc9, 0x3a, 0xda, 0x7b, 0x74, 0x6c, 0xe5,
        0xa9, 0x77, 0xdc, 0xc3, 0x2a, 0x2b, 0xf3, 0xe0, 0xa1, 0x0f, 0x18, 0x89, 0x4c, 0xde, 0xab, 0x1f,
        0xe9, 0x01, 0xd8, 0x13, 0x41, 0xae, 0x17, 0x91, 0xc5, 0x92, 0x75, 0xb4, 0xf6, 0xe8, 0xd9, 0xcb,
        0x52, 0xef, 0xb9, 0x86, 0x54, 0x57, 0xe7, 0xc1, 0x42, 0x1e, 0x31, 0x12, 0x99, 0xbd, 0x56, 0x3f,
        0xd2, 0x03, 0xb0, 0x26, 0x83, 0x5c, 0x2f, 0x23, 0x8b, 0x24, 0xeb, 0x69, 0xed, 0xd1, 0xb3, 0x96,
        0xa5, 0xdf, 0x73, 0x0c, 0xa8, 0xaf, 0xcf, 0x82, 0x84, 0x3c, 0x62, 0x25, 0x33, 0x7a, 0xac, 0x7f,
        0xa4, 0x07, 0x60, 0x4d, 0x06, 0xb8, 0x5e, 0x47, 0x16, 0x49, 0xd6, 0xd3, 0xdb, 0xa3, 0x67, 0x2d,
        0x4b, 0xbe, 0xe6, 0x19, 0x51, 0x5f, 0x9f, 0x05, 0x08, 0x78, 0xc4, 0x4a, 0x66, 0xf5, 0x58
    };

    explicit AOS_Packer(std::ofstream& f, std::string n, bool tx = false) : fout(f), out_name(std::move(n)), tx_mode(tx) {
        frame.resize(LRPT::CADU_BYTES, 0);
        reset_frame();
    }

    // XOR CCSDS PN (1020 bytes = 4 * 255-byte PN periods)
    static inline void prbs_xor_payload(uint8_t* f1024) {
        uint8_t* p = f1024 + 4;
        for (size_t blk = 0; blk < 4; ++blk, p += 255) {
            for (size_t i = 0; i < 255; ++i)
                p[i] ^= CCSDS_PN[i];
        }
    }

    // In-place NRZ-M on packed bytes (SWAR MSB-to-LSB prefix-XOR per byte)
    inline void nrzm_encode_inplace(uint8_t* data, size_t n) {
        uint8_t prev = nrzm_prev & 1u;
        for (size_t j = 0; j < n; ++j) {
            uint8_t x = data[j];
            x ^= static_cast<uint8_t>(x >> 1);
            x ^= static_cast<uint8_t>(x >> 2);
            x ^= static_cast<uint8_t>(x >> 4);
            x ^= static_cast<uint8_t>(0u - prev);
            data[j] = x;
            prev = x & 1u;
        }
        nrzm_prev = prev;
    }

    void reset_frame() {
        std::fill(frame.begin(), frame.end(), 0);
        // ASM
        frame[0] = 0x1A; frame[1] = 0xCF; frame[2] = 0xFC; frame[3] = 0x1D;
        // TFID (version+VCID)
        frame[4] = 0x40; frame[5] = 0x05;
        // MCFC
        frame[6] = static_cast<uint8_t>((mcfc >> 16) & 0xFF);
        frame[7] = static_cast<uint8_t>((mcfc >> 8) & 0xFF);
        frame[8] = static_cast<uint8_t>(mcfc & 0xFF);
        // Reserved/coding
        frame[9] = frame[10] = frame[11] = 0x00;
        // FHP placeholder
        frame[12] = 0x00; frame[13] = 0x00;
        mpdu_pos = 0; first_header_pos = -1;
    }

    void finalize_frame() {
        // Fill FHP
        const uint16_t fhp = (first_header_pos < 0) ? 0x07FFu : static_cast<uint16_t>(first_header_pos);
        frame[12] = static_cast<uint8_t>(fhp >> 8);
        frame[13] = static_cast<uint8_t>(fhp & 0xFF);

        // Compute RS tail over bytes
        write_rs(frame.data());

        if (tx_mode) {
            prbs_xor_payload(frame.data());
            nrzm_encode_inplace(frame.data(), LRPT::CADU_BYTES);
        }

        // Write the full CADU
        fout.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(LRPT::CADU_BYTES));
        if (!fout) fatal("Short write to " + out_name);
        mcfc = (mcfc + 1) & 0xFFFFFFu;
        reset_frame();
    }

    size_t write_into_mpdu(const uint8_t* src, size_t len) {
        if (mpdu_pos >= LRPT::MPDU_BYTES) return 0;
        size_t room = LRPT::MPDU_BYTES - mpdu_pos;
        size_t take = std::min(len, room);
        if (take) {
            std::memcpy(&frame[LRPT::HEADER_BYTES + mpdu_pos], src, take);
            mpdu_pos += take;
        }
        return take;
    }

    void write_packet(const std::vector<uint8_t>& pkt) {
        // Ensure the primary and secondary header do not straddle frames
        const uint16_t pw = (static_cast<uint16_t>(pkt[0]) << 8) | static_cast<uint16_t>(pkt[1]);
        bool has_sechdr = (pw & 0x0800u) != 0;
        size_t need_front = has_sechdr ? (6 + 14) : 6;
        size_t remaining = (mpdu_pos < LRPT::MPDU_BYTES) ? (LRPT::MPDU_BYTES - mpdu_pos) : 0;
        if (remaining < need_front) finalize_frame();
        if (first_header_pos < 0) first_header_pos = static_cast<int>(mpdu_pos);

        // Write, spilling across frames as needed
        size_t off = 0;
        while (off < pkt.size()) {
            size_t t = write_into_mpdu(pkt.data() + off, pkt.size() - off);
            off += t;
            if (off < pkt.size()) {
                finalize_frame();
                first_header_pos = -1; // continuation frame => FHP = 0x7FF
            }
        }
    }

    void flush() {
        if (mpdu_pos > 0 || first_header_pos >= 0) finalize_frame();
    }
};

// -----------------------------------------------------------------------------
// Main
// -----------------------------------------------------------------------------
int main(int argc, char** argv) try {
    AppConfig cfg; if (!cfg.parse(argc, argv)) return 1;

    if (cfg.verbose) {
        std::cout << "Output: " << cfg.output << "\n";
        std::cout << "Quality: " << cfg.quality << "\n";
        std::cout << "Channels:" << "\n";
        for (const auto& kv : cfg.channelFiles) std::cout << "  APID " << kv.first << ": " << kv.second << "\n";
    }

    // Load three images
    std::vector<std::pair<uint16_t, Image>> inputs; inputs.reserve(3);
    for (const auto& kv : cfg.channelFiles)
        inputs.emplace_back(kv.first, load_png(kv.second));

    // Verify identical sizes
    int W = inputs[0].second.w, H = inputs[0].second.h;
    for (auto& kv : inputs)
        if (kv.second.w != W || kv.second.h != H) fatal("All input images must have identical dimensions");

    int blocks_x = W / 8; // 1568/8 = 196
    int blocks_y = H / 8; // height/8 rows
    if ((blocks_x % LRPT::MCUS_PER_SEGMENT) != 0) fatal("Width/8 must be divisible by 14");

    int intervals_per_row = LRPT::SEGMENTS_PER_STRIP; // 14
    int intervals_total = blocks_y * intervals_per_row;

    if (cfg.verbose)
        std::cout << "Geometry: " << W << "x" << H << "  blocks: " << blocks_x << " x " << blocks_y << "\n";

    // JPEG encode each channel and split entropy
    struct Channel { uint16_t apid; std::vector<std::vector<uint8_t>> chunks; };
    std::vector<Channel> channels; channels.reserve(3);

    for (auto& kv : inputs) {
        if (cfg.verbose) std::cout << "Encoding JPEG for APID " << kv.first << "..." << std::flush;
        auto jpg = jpeg_encode(kv.second, cfg.quality);
        auto ec = split_entropy(jpg);
        if (cfg.verbose) std::cout << " found " << ec.chunks.size() << " intervals\n";
        channels.emplace_back(Channel{ kv.first, std::move(ec.chunks) });
    }

    // Sort channels once for deterministic APID order
    std::sort(channels.begin(), channels.end(), [](const Channel& a, const Channel& b) { return a.apid < b.apid; });

    for (auto& ch : channels) {
        if (static_cast<int>(ch.chunks.size()) != intervals_total)
            fatal("APID " + std::to_string(ch.apid) + ": unexpected interval count");
    }

    // Build packets row‑major: for each 8‑line row, emit 14 intervals per APID.
    std::vector<std::vector<uint8_t>> packets;
    packets.reserve(static_cast<size_t>(intervals_total) * 3 + blocks_y);

    auto emit_row_for = [&](int row, const Channel& ch) {
        int base = row * intervals_per_row;
        for (int s = 0; s < intervals_per_row; ++s) {
            size_t idx = static_cast<size_t>(base + s);
            bool is_first = (s == 0);
            bool is_last = (s == intervals_per_row - 1);
            uint8_t gf = is_first ? 1 : (is_last ? 2 : 0); // FIRST/CONT/LAST

            // Cleaned entropy slice for this 14‑MCU interval
            auto& raw = ch.chunks[idx];
            auto cleaned = destuff_ff00(raw);

            std::vector<uint8_t> pkt; pkt.reserve(64 + 14 + cleaned.size());
            uint8_t mcu_val = static_cast<uint8_t>(s * LRPT::MCUS_PER_SEGMENT); // 0,14,...,182
            uint8_t qbyte = static_cast<uint8_t>(cfg.quality);

            make_space_packet(pkt, ch.apid, gf, take_seq(), cleaned, mcu_val, qbyte);
            packets.emplace_back(std::move(pkt));
        }
    };

    for (int row = 0; row < blocks_y; ++row) {
        for (const auto& ch : channels)
            emit_row_for(row, ch);
        
        // Service packet once per row
        std::vector<uint8_t> svc;
        make_service_packet(svc);
        packets.emplace_back(std::move(svc));
    }

    // Pack into CADU frames
    std::ofstream fout(cfg.output, std::ios::binary);
    if (!fout) fatal("Cannot create output: " + cfg.output);

    if (cfg.verbose) std::cout << "Packing into CADU...\n";
    AOS_Packer packer(fout, cfg.output, cfg.mode == AppConfig::Mode::TX);
    for (auto& pkt : packets) packer.write_packet(pkt);
    packer.flush();
    fout.close();

    if (cfg.verbose) {
        std::cout << "Done. Wrote: " << cfg.output << (cfg.mode == AppConfig::Mode::TX ? " (TX mode)" : "") << "\n";
        std::cout << "Packets: " << packets.size() << " (~ " << (blocks_y * (LRPT::SEGMENTS_PER_STRIP * 3 + 1)) << ")\n";
    }

    RS::destroy();
    return 0;
}
catch (const std::exception& e) {
    std::cerr << "ERROR: " << e.what() << "\n";
    RS::destroy();
    return 1;
}
