#include <filesystem>
#include <string_view>

#include <synthrt/Support/Json.h>

#include <analysisutil/ManifestValues.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    srt::JsonValue parse(std::string_view text) {
        stdc::json::ParseError error;
        auto value = srt::JsonValue::fromJson(text, false, &error);
        BOOST_REQUIRE_EQUAL(static_cast<int>(error.code),
                            static_cast<int>(stdc::json::ParseError::NoError));
        return value;
    }

}

BOOST_AUTO_TEST_SUITE(test_ManifestValues)

BOOST_AUTO_TEST_CASE(test_ManifestValues_ResolvesPathsAgainstTheDeclaration) {
    const std::filesystem::path base = "/packages/rmvpe/analyzers/f0";

    auto relative = otter::manifest::readPath(parse("\"./rmvpe.onnx\""), base, "model");
    BOOST_REQUIRE(relative);
    BOOST_CHECK_EQUAL(relative.take(), base / "rmvpe.onnx");

    auto absolute = otter::manifest::readPath(parse("\"/opt/models/rmvpe.onnx\""), base, "model");
    BOOST_REQUIRE(absolute);
    BOOST_CHECK_EQUAL(absolute.take(), std::filesystem::path("/opt/models/rmvpe.onnx"));

    // Spec 2.4 counts \ as a separator as well, so the two spellings must name the same file on
    // every host.
    auto backslashed =
        otter::manifest::readPath(parse(R"("an\\analyzers\\model.onnx")"), base, "model");
    auto slashed = otter::manifest::readPath(parse("\"an/analyzers/model.onnx\""), base, "model");
    BOOST_REQUIRE(backslashed);
    BOOST_REQUIRE(slashed);
    BOOST_CHECK_EQUAL(backslashed.take(), slashed.take());

    BOOST_CHECK(!otter::manifest::readPath(parse("\"\""), base, "model"));
    BOOST_CHECK(!otter::manifest::readPath(parse("16000"), base, "model"));
}

BOOST_AUTO_TEST_CASE(test_ManifestValues_ReadsNumbersInRange) {
    BOOST_CHECK_EQUAL(otter::manifest::readPositiveInt(parse("16000"), "sampleRate").take(), 16000);
    BOOST_CHECK(!otter::manifest::readPositiveInt(parse("0"), "sampleRate"));
    BOOST_CHECK(!otter::manifest::readPositiveInt(parse("-1"), "sampleRate"));
    // A rate written as a decimal is a typing error, and rounding it would conceal the error.
    BOOST_CHECK(!otter::manifest::readPositiveInt(parse("16000.5"), "sampleRate"));

    BOOST_CHECK_CLOSE(otter::manifest::readPositiveDouble(parse("0.01"), "interval").take(), 0.01,
                      1e-9);
    BOOST_CHECK(!otter::manifest::readPositiveDouble(parse("0"), "interval"));

    // An overflowing exponent parses as an infinity, which is not a value either reader accepts.
    for (const char *text : {"1e999", "-1e999"}) {
        auto positive = otter::manifest::readPositiveDouble(parse(text), "interval");
        BOOST_REQUIRE_MESSAGE(!positive, text);
        BOOST_CHECK(positive.error().code() == srt::Error::InvalidFormat);
        BOOST_CHECK_MESSAGE(positive.error().message().find("finite") != std::string::npos, text);

        auto unit = otter::manifest::readUnitDouble(parse(text), "threshold");
        BOOST_REQUIRE_MESSAGE(!unit, text);
        BOOST_CHECK(unit.error().code() == srt::Error::InvalidFormat);
        BOOST_CHECK_MESSAGE(unit.error().message().find("finite") != std::string::npos, text);
    }

    BOOST_CHECK_CLOSE(otter::manifest::readUnitDouble(parse("0.03"), "threshold").take(), 0.03,
                      1e-9);
    BOOST_CHECK(otter::manifest::readUnitDouble(parse("0"), "threshold"));
    BOOST_CHECK(otter::manifest::readUnitDouble(parse("1"), "threshold"));
    BOOST_CHECK(!otter::manifest::readUnitDouble(parse("1.5"), "threshold"));
}

BOOST_AUTO_TEST_CASE(test_ManifestValues_ReadsStringSets) {
    auto list = otter::manifest::readStringList(parse("[\"zh\", \"ja\"]"), "languages");
    BOOST_REQUIRE(list);
    const auto values = list.take();
    BOOST_REQUIRE_EQUAL(values.size(), 2u);
    BOOST_CHECK_EQUAL(values[0], "zh");
    BOOST_CHECK_EQUAL(values[1], "ja");

    BOOST_CHECK(!otter::manifest::readStringList(parse("[\"zh\", \"zh\"]"), "languages"));
    BOOST_CHECK(!otter::manifest::readStringList(parse("[\"\"]"), "languages"));
    BOOST_CHECK(!otter::manifest::readStringList(parse("\"zh\""), "languages"));
}

BOOST_AUTO_TEST_CASE(test_ManifestValues_RejectsAKeyTheContractDoesNotDefine) {
    const auto object = parse("{\"model\": \"a\", \"sampleRate\": 1}").toObject();
    BOOST_CHECK(otter::manifest::rejectUnknownKeys(object, {"model", "sampleRate"}, "here"));

    auto refused = otter::manifest::rejectUnknownKeys(object, {"model"}, "here");
    BOOST_REQUIRE(!refused);
    BOOST_CHECK(refused.error().message().find("sampleRate") != std::string::npos);
}

// Languages are ISO 639-3 codes and schemes follow wolf's grammar, the same grammars a host
// reads from a singer, so that an identifier passes between the two unchanged.
BOOST_AUTO_TEST_CASE(test_ManifestValues_ReadsLanguagesAndSchemes) {
    BOOST_CHECK_EQUAL(otter::manifest::readLanguage(parse("\"cmn\""), "language").take(), "cmn");
    for (const char *wrong : {"\"zh\"", "\"CMN\"", "\"cmn1\"", "\"\"", "3"}) {
        BOOST_CHECK_MESSAGE(!otter::manifest::readLanguage(parse(wrong), "language"), wrong);
    }

    auto list = otter::manifest::readLanguageList(parse(R"(["cmn", "jpn"])"), "languages");
    BOOST_REQUIRE(list);
    BOOST_CHECK_EQUAL(list->size(), 2u);
    BOOST_CHECK(!otter::manifest::readLanguageList(parse(R"(["cmn", "cmn"])"), "languages"));
    BOOST_CHECK(!otter::manifest::readLanguageList(parse(R"(["cmn", "ja"])"), "languages"));

    for (const char *right : {"\"pinyin\"", "\"cmn-pinyin\"", "\"x-sampa2\""}) {
        BOOST_CHECK_MESSAGE(static_cast<bool>(otter::manifest::readScheme(parse(right), "scheme")),
                            right);
    }
    for (const char *wrong :
         {"\"Pinyin\"", "\"-pinyin\"", "\"pinyin-\"", "\"pin--yin\"", "\"pin yin\"", "\"\""}) {
        BOOST_CHECK_MESSAGE(!otter::manifest::readScheme(parse(wrong), "scheme"), wrong);
    }
}

BOOST_AUTO_TEST_SUITE_END()
