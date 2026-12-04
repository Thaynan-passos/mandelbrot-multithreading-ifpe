#ifndef MANDELBROT_IMAGE_EXPORT_HPP
#define MANDELBROT_IMAGE_EXPORT_HPP

#include "mandelbrot.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace mandelbrot_img
{

    // ============================================================================
    // Constantes de Paleta LUT e Formato BMP 24 bits (sem dependencias externas)
    // ============================================================================
    constexpr size_t PALETTE_SIZE = 256;
    constexpr uint32_t BMP_FILE_HEADER_SIZE = 14u;
    constexpr uint32_t BMP_INFO_HEADER_SIZE = 40u;
    constexpr uint32_t BMP_PIXEL_OFFSET = BMP_FILE_HEADER_SIZE + BMP_INFO_HEADER_SIZE;
    constexpr uint16_t BMP_BITS_PER_PIXEL = 24u;
    constexpr uint32_t BMP_BYTES_PER_PIXEL = 3u;
    constexpr uint32_t BMP_ROW_ALIGNMENT = 4u;
    constexpr uint16_t BMP_COLOR_PLANES = 1u;
    constexpr uint32_t BMP_COMPRESSION_NONE = 0u;
    constexpr uint32_t BMP_DEFAULT_PPM = 2835u; // ~72 DPI

    struct RgbColor
    {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;
    };

    inline uint8_t lerpChannel(uint8_t a, uint8_t b, double t)
    {
        const double val = static_cast<double>(a) +
                           (static_cast<double>(b) - static_cast<double>(a)) * t;
        const long rounded = std::lround(std::clamp(val, 0.0, 255.0));
        return static_cast<uint8_t>(rounded);
    }

    /**
     * Constroi uma paleta 1D deterministica (LUT de 256 cores) inspirada em gradientes
     * classicos para visualizacao do conjunto de Mandelbrot.
     */
    inline std::array<RgbColor, PALETTE_SIZE> buildDefaultPalette()
    {
        constexpr size_t NUM_STOPS = 6;
        const std::array<RgbColor, NUM_STOPS> stops = {{{0, 7, 100},
                                                        {32, 107, 203},
                                                        {237, 255, 255},
                                                        {255, 170, 0},
                                                        {120, 30, 0},
                                                        {0, 7, 100}}};

        std::array<RgbColor, PALETTE_SIZE> palette{};
        const size_t numSegments = NUM_STOPS - 1;
        for (size_t i = 0; i < PALETTE_SIZE; ++i)
        {
            const double pos =
                (static_cast<double>(i) / static_cast<double>(PALETTE_SIZE - 1)) *
                static_cast<double>(numSegments);
            const size_t seg = std::min(numSegments - 1, static_cast<size_t>(pos));
            const double frac = pos - static_cast<double>(seg);
            palette[i] = {
                lerpChannel(stops[seg].r, stops[seg + 1].r, frac),
                lerpChannel(stops[seg].g, stops[seg + 1].g, frac),
                lerpChannel(stops[seg].b, stops[seg + 1].b, frac)};
        }
        return palette;
    }

    /**
     * Mapeia o numero de iteracoes de um pixel para RGB via normalizacao logaritmica.
     * Pontos no interior do conjunto (iter >= maxIter) recebem preto (0, 0, 0).
     */
    inline RgbColor mapIterationToColor(uint16_t iter, int maxIter,
                                        const std::array<RgbColor, PALETTE_SIZE> &palette)
    {
        if (maxIter <= 0 || static_cast<int>(iter) >= maxIter)
        {
            return {0, 0, 0};
        }
        const double normalized =
            std::log1p(static_cast<double>(iter)) /
            std::log1p(static_cast<double>(maxIter));
        const double clamped = std::clamp(normalized, 0.0, 1.0);
        const size_t idx = static_cast<size_t>(
            clamped * static_cast<double>(PALETTE_SIZE - 1));
        return palette[idx];
    }

    inline void writeLe16(std::vector<uint8_t> &buf, uint16_t value)
    {
        buf.push_back(static_cast<uint8_t>(value & 0xFFu));
        buf.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    }

    inline void writeLe32(std::vector<uint8_t> &buf, uint32_t value)
    {
        buf.push_back(static_cast<uint8_t>(value & 0xFFu));
        buf.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
    }

    /**
     * Exporta o buffer de iteracoes como imagem BMP 24 bits deterministica (BGR bottom-up).
     */
    inline void exportBmp24(const std::filesystem::path &outputPath,
                            const mandelbrot::Image &img,
                            int width, int height, int maxIter)
    {
        if (width <= 0 || height <= 0)
        {
            throw std::invalid_argument("Dimensoes da imagem devem ser positivas para exportacao BMP.");
        }
        const size_t expectedSize = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (img.size() != expectedSize)
        {
            throw std::invalid_argument("Tamanho do buffer de imagem nao corresponde a largura x altura.");
        }

        if (outputPath.has_parent_path())
        {
            std::filesystem::create_directories(outputPath.parent_path());
        }

        const uint32_t rowBytes = static_cast<uint32_t>(width) * BMP_BYTES_PER_PIXEL;
        const uint32_t paddedRowBytes =
            (rowBytes + (BMP_ROW_ALIGNMENT - 1u)) & ~(BMP_ROW_ALIGNMENT - 1u);
        const uint32_t rowPadding = paddedRowBytes - rowBytes;
        const uint32_t pixelDataSize = paddedRowBytes * static_cast<uint32_t>(height);
        const uint32_t fileSize = BMP_PIXEL_OFFSET + pixelDataSize;

        std::vector<uint8_t> header;
        header.reserve(BMP_PIXEL_OFFSET);

        // BITMAPFILEHEADER (14 bytes)
        header.push_back(static_cast<uint8_t>('B'));
        header.push_back(static_cast<uint8_t>('M'));
        writeLe32(header, fileSize);
        writeLe16(header, 0u);
        writeLe16(header, 0u);
        writeLe32(header, BMP_PIXEL_OFFSET);

        // BITMAPINFOHEADER (40 bytes)
        writeLe32(header, BMP_INFO_HEADER_SIZE);
        writeLe32(header, static_cast<uint32_t>(width));
        writeLe32(header, static_cast<uint32_t>(height));
        writeLe16(header, BMP_COLOR_PLANES);
        writeLe16(header, BMP_BITS_PER_PIXEL);
        writeLe32(header, BMP_COMPRESSION_NONE);
        writeLe32(header, pixelDataSize);
        writeLe32(header, BMP_DEFAULT_PPM);
        writeLe32(header, BMP_DEFAULT_PPM);
        writeLe32(header, 0u);
        writeLe32(header, 0u);

        std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
        {
            throw std::runtime_error("Nao foi possivel abrir o arquivo BMP '" +
                                     outputPath.filename().string() + "' para escrita.");
        }

        out.write(reinterpret_cast<const char *>(header.data()),
                  static_cast<std::streamsize>(header.size()));

        const auto palette = buildDefaultPalette();
        std::vector<uint8_t> rowBuffer(paddedRowBytes, 0u);

        for (int y = height - 1; y >= 0; --y)
        {
            const size_t srcOffset = static_cast<size_t>(y) * static_cast<size_t>(width);
            size_t dstOffset = 0;
            for (int x = 0; x < width; ++x)
            {
                const RgbColor color =
                    mapIterationToColor(img[srcOffset + static_cast<size_t>(x)], maxIter, palette);
                rowBuffer[dstOffset++] = color.b;
                rowBuffer[dstOffset++] = color.g;
                rowBuffer[dstOffset++] = color.r;
            }
            for (uint32_t p = 0; p < rowPadding; ++p)
            {
                rowBuffer[dstOffset++] = 0u;
            }
            out.write(reinterpret_cast<const char *>(rowBuffer.data()),
                      static_cast<std::streamsize>(paddedRowBytes));
        }

        if (!out.good())
        {
            throw std::runtime_error("Erro ao gravar os pixels no arquivo BMP '" +
                                     outputPath.filename().string() + "'.");
        }
    }

} // namespace mandelbrot_img

#endif // MANDELBROT_IMAGE_EXPORT_HPP
