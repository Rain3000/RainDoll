#include <doctest.h>

#include "PsdImport.h"

#include "Psd/Psd.h"
#include "Psd/PsdExport.h"
#include "Psd/PsdMallocAllocator.h"
#include "Psd/PsdNativeFile.h"

#include <cstdint>
#include <filesystem>
#include <vector>

using namespace aerig;

TEST_CASE("PSD importer loads multi-layer PSD preserving canvas, positions, order, and RGBA pixels")
{
    const std::filesystem::path tempPath = std::filesystem::temp_directory_path() / L"ae_rig_test_sample.psd";

    // Use psd_sdk's exporter to create a real 2-layer 8-bit RGB+Alpha PSD file.
    {
        psd::MallocAllocator allocator;
        psd::NativeFile file(&allocator);
        REQUIRE(file.OpenWrite(tempPath.c_str()));

        psd::ExportDocument* exportDoc =
            psd::CreateExportDocument(&allocator, 200, 120, 8, psd::exportColorMode::RGB);
        REQUIRE(exportDoc != nullptr);

        // Layer 0 (bottom): "body" at (10, 20) .. (18, 26) -> 8x6 solid red with alpha=200
        const unsigned int bodyIdx = psd::AddLayer(exportDoc, &allocator, "body");
        const std::vector<std::uint8_t> bodyR(8 * 6, 240);
        const std::vector<std::uint8_t> bodyG(8 * 6, 30);
        const std::vector<std::uint8_t> bodyB(8 * 6, 40);
        const std::vector<std::uint8_t> bodyA(8 * 6, 200);
        psd::UpdateLayer(exportDoc, &allocator, bodyIdx, psd::exportChannel::RED, 10, 20, 18, 26, bodyR.data(), psd::compressionType::RLE);
        psd::UpdateLayer(exportDoc, &allocator, bodyIdx, psd::exportChannel::GREEN, 10, 20, 18, 26, bodyG.data(), psd::compressionType::RLE);
        psd::UpdateLayer(exportDoc, &allocator, bodyIdx, psd::exportChannel::BLUE, 10, 20, 18, 26, bodyB.data(), psd::compressionType::RLE);
        psd::UpdateLayer(exportDoc, &allocator, bodyIdx, psd::exportChannel::ALPHA, 10, 20, 18, 26, bodyA.data(), psd::compressionType::RLE);

        // Layer 1 (top): "head" at (50, 5) .. (54, 9) -> 4x4 solid green with alpha=255
        const unsigned int headIdx = psd::AddLayer(exportDoc, &allocator, "head");
        const std::vector<std::uint8_t> headR(4 * 4, 20);
        const std::vector<std::uint8_t> headG(4 * 4, 220);
        const std::vector<std::uint8_t> headB(4 * 4, 60);
        const std::vector<std::uint8_t> headA(4 * 4, 255);
        psd::UpdateLayer(exportDoc, &allocator, headIdx, psd::exportChannel::RED, 50, 5, 54, 9, headR.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, headIdx, psd::exportChannel::GREEN, 50, 5, 54, 9, headG.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, headIdx, psd::exportChannel::BLUE, 50, 5, 54, 9, headB.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, headIdx, psd::exportChannel::ALPHA, 50, 5, 54, 9, headA.data(), psd::compressionType::RAW);

        psd::WriteDocument(exportDoc, &allocator, &file);
        psd::DestroyExportDocument(exportDoc, &allocator);
        file.Close();
    }

    const PsdImportResult imported = LoadPsdFile(tempPath);
    std::error_code removeErr;
    std::filesystem::remove(tempPath, removeErr);

    REQUIRE(imported.Ok());
    CHECK(imported.canvasWidth == 200u);
    CHECK(imported.canvasHeight == 120u);
    REQUIRE(imported.layers.size() == 2);

    const ImageLayer& body = imported.layers[0];
    CHECK(body.name == "body");
    CHECK(body.width == 8u);
    CHECK(body.height == 6u);
    CHECK(body.position.x == doctest::Approx(10.0f));
    CHECK(body.position.y == doctest::Approx(20.0f));
    CHECK(body.visible);
    CHECK(body.opacity == doctest::Approx(1.0f));
    REQUIRE(body.rgbaPixels.size() == 8u * 6u * 4u);
    CHECK(body.rgbaPixels[0] == 240);
    CHECK(body.rgbaPixels[1] == 30);
    CHECK(body.rgbaPixels[2] == 40);
    CHECK(body.rgbaPixels[3] == 200);

    const ImageLayer& head = imported.layers[1];
    CHECK(head.name == "head");
    CHECK(head.width == 4u);
    CHECK(head.height == 4u);
    CHECK(head.position.x == doctest::Approx(50.0f));
    CHECK(head.position.y == doctest::Approx(5.0f));
    CHECK(head.visible);
    REQUIRE(head.rgbaPixels.size() == 4u * 4u * 4u);
    CHECK(head.rgbaPixels[0] == 20);
    CHECK(head.rgbaPixels[1] == 220);
    CHECK(head.rgbaPixels[2] == 60);
    CHECK(head.rgbaPixels[3] == 255);
}

TEST_CASE("PSD importer loads 16-bit RGB+Alpha PSD layers cleanly")
{
    const std::filesystem::path tempPath = std::filesystem::temp_directory_path() / L"ae_rig_test_16bit.psd";
    {
        psd::MallocAllocator allocator;
        psd::NativeFile file(&allocator);
        REQUIRE(file.OpenWrite(tempPath.c_str()));

        psd::ExportDocument* exportDoc =
            psd::CreateExportDocument(&allocator, 64, 48, 16, psd::exportColorMode::RGB);
        REQUIRE(exportDoc != nullptr);

        const unsigned int layer0 = psd::AddLayer(exportDoc, &allocator, "layer16_a");
        const std::vector<std::uint16_t> r0(4 * 4, 0xCC00u);
        const std::vector<std::uint16_t> g0(4 * 4, 0x4400u);
        const std::vector<std::uint16_t> b0(4 * 4, 0x2200u);
        const std::vector<std::uint16_t> a0(4 * 4, 0xFF00u);
        psd::UpdateLayer(exportDoc, &allocator, layer0, psd::exportChannel::RED, 4, 6, 8, 10, r0.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, layer0, psd::exportChannel::GREEN, 4, 6, 8, 10, g0.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, layer0, psd::exportChannel::BLUE, 4, 6, 8, 10, b0.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, layer0, psd::exportChannel::ALPHA, 4, 6, 8, 10, a0.data(), psd::compressionType::RAW);

        const unsigned int layer1 = psd::AddLayer(exportDoc, &allocator, "layer16_b");
        const std::vector<std::uint16_t> r1(4 * 4, 0x1100u);
        const std::vector<std::uint16_t> g1(4 * 4, 0xEE00u);
        const std::vector<std::uint16_t> b1(4 * 4, 0x3300u);
        const std::vector<std::uint16_t> a1(4 * 4, 0x8000u);
        psd::UpdateLayer(exportDoc, &allocator, layer1, psd::exportChannel::RED, 20, 12, 24, 16, r1.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, layer1, psd::exportChannel::GREEN, 20, 12, 24, 16, g1.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, layer1, psd::exportChannel::BLUE, 20, 12, 24, 16, b1.data(), psd::compressionType::RAW);
        psd::UpdateLayer(exportDoc, &allocator, layer1, psd::exportChannel::ALPHA, 20, 12, 24, 16, a1.data(), psd::compressionType::RAW);

        psd::WriteDocument(exportDoc, &allocator, &file);
        psd::DestroyExportDocument(exportDoc, &allocator);
        file.Close();
    }

    const PsdImportResult imported = LoadPsdFile(tempPath);
    std::error_code removeErr;
    std::filesystem::remove(tempPath, removeErr);

    REQUIRE(imported.Ok());
    REQUIRE(imported.layers.size() == 2);
    CHECK(imported.layers[0].name == "layer16_a");
    CHECK(imported.layers[0].position.x == doctest::Approx(4.0f));
    CHECK(imported.layers[0].position.y == doctest::Approx(6.0f));
    CHECK(imported.layers[0].rgbaPixels[0] == 0xCC);
    CHECK(imported.layers[0].rgbaPixels[1] == 0x44);
    CHECK(imported.layers[0].rgbaPixels[2] == 0x22);
    CHECK(imported.layers[0].rgbaPixels[3] == 0xFF);

    CHECK(imported.layers[1].name == "layer16_b");
    CHECK(imported.layers[1].position.x == doctest::Approx(20.0f));
    CHECK(imported.layers[1].position.y == doctest::Approx(12.0f));
    CHECK(imported.layers[1].rgbaPixels[0] == 0x11);
    CHECK(imported.layers[1].rgbaPixels[1] == 0xEE);
    CHECK(imported.layers[1].rgbaPixels[2] == 0x33);
    CHECK(imported.layers[1].rgbaPixels[3] == 0x80);
}

TEST_CASE("PSD importer rejects empty, invalid, and missing files")
{
    CHECK_FALSE(DecodePsdMemory({}).Ok());
    const std::vector<std::uint8_t> bad = {'N', 'O', 'P', 'S', 'D', 0, 1, 2};
    CHECK_FALSE(DecodePsdMemory(bad).Ok());
    CHECK_FALSE(LoadPsdFile(std::filesystem::temp_directory_path() / L"nonexistent_ae_rig_file.psd").Ok());
}
