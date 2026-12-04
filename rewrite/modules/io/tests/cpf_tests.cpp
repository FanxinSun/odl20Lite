// cpf_tests.cpp — SPEC-io-formats.md §8, IOFM-A-009/013.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <odl/io/cpf.hpp>

#include <fstream>
#include <sstream>
#include <string>

using namespace odl;
using namespace odl::io;
using Catch::Matchers::WithinAbs;

namespace {

std::string slurp_cpf(const char* path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// `CPF2`'s own printed sample (target gps35, source AIU), copied verbatim --
/// free format, whitespace-tokenised, the same "no reconstruction needed"
/// simplicity `crd_tests.cpp`'s own fixtures rely on.
const char* kSample =
"H1 CPF 2 AIU 2005 11 16 4 320 1 gps35\n"
"H2 9305401 3535 22779 2005 11 15 23 59 47 2005 11 20 23 29 47 900 1 1 0 0 0 1\n"
"H9\n"
"10 0 53689 86387.000000 0 -13785362.868 -12150743.695 19043830.747\n"
"10 0 53690    887.000000 0 -13656536.158 -14288496.731 17628980.237\n";

}  // namespace

TEST_CASE("IOFM-A-009  read_cpf on CPF2's own printed sample header and "
          "position records reproduces every field",
          "[io][cpf]") {
    auto f = read_cpf(kSample);
    REQUIRE(f.has_value());
    CHECK(f->header1.version == 2);
    CHECK(f->header1.source == "AIU");
    CHECK(f->header1.prod_year == 2005);
    CHECK(f->header1.sequence_number == 320);
    CHECK(f->header1.target_name == "gps35");
    CHECK(f->header1.notes.empty());

    CHECK(f->header2.ilrs_id == 9305401);
    CHECK(f->header2.sic == 3535);
    CHECK(f->header2.norad_id == 22779);
    CHECK(f->header2.start_year == 2005);
    CHECK(f->header2.table_step_s == 900);
    CHECK(f->header2.target_location == 1);

    REQUIRE(f->positions.size() == 2);
    CHECK(f->positions[0].direction == CpfDirectionFlag::Common);
    CHECK(f->positions[0].mjd == 53689);
    CHECK_THAT(f->positions[0].seconds_of_day, WithinAbs(86387.0, 1e-6));
    CHECK_THAT(f->positions[0].x_m, WithinAbs(-13785362.868, 1e-3));
    CHECK_THAT(f->positions[1].z_m, WithinAbs(17628980.237, 1e-3));
}

TEST_CASE("IOFM-A-004c  an unrecognised CPF record type refuses IOFM-F-004",
          "[io][cpf]") {
    auto f = read_cpf("H1 CPF 2 AIU 2005 11 16 4 320 1 gps35\n"
                       "H2 9305401 3535 22779 2005 11 15 23 59 47 2005 11 20 23 29 47 900 1 1 0 0 0 1\n"
                       "H9\nZZ garbage\n");
    REQUIRE_FALSE(f.has_value());
    CHECK(f.error().id == "IOFM-F-004");
}

TEST_CASE("IOFM-A-013e  CPF round-trips: read(write(read(fixture))) == read(fixture)",
          "[io][cpf][gate]") {
    auto f1 = read_cpf(kSample);
    REQUIRE(f1.has_value());
    auto text2 = write_cpf(*f1);
    REQUIRE(text2.has_value());
    auto f2 = read_cpf(*text2);
    REQUIRE(f2.has_value());
    CHECK(*f1 == *f2);
}

TEST_CASE("IOFM-A-051  real data: pinned LightSail-2 CPF v1.01 file reproduces header and 7201 position records",
          "[io][cpf][real][v1]") {
    auto f = read_cpf(slurp_cpf(ODL_LIGHTSAIL2_CPF_190831));
    REQUIRE(f.has_value());
    CHECK(f->header1.version == 1);
    CHECK(f->header1.source == "NXT");
    CHECK(f->header1.prod_year == 2019);
    CHECK(f->header1.prod_month == 8);
    CHECK(f->header1.prod_day == 30);
    CHECK(f->header1.prod_hour == 19);
    CHECK(f->header1.sequence_number == 7428);
    CHECK(f->header1.sub_daily_sequence_number == 0);
    CHECK(f->header1.target_name == "lightsail2");

    CHECK(f->header2.ilrs_id == 1903629);
    CHECK(f->header2.sic == 4202);
    CHECK(f->header2.norad_id == 44420);
    CHECK(f->header2.table_step_s == 60);
    CHECK(f->header2.reference_frame == 0);
    CHECK(f->header2.com_correction == 0);
    CHECK(f->header2.target_location == 0);

    REQUIRE(f->positions.size() == 7201);
    CHECK(f->positions.front().mjd == 58726);
    CHECK_THAT(f->positions.front().seconds_of_day, WithinAbs(0.0, 1e-6));
    CHECK_THAT(f->positions.front().x_m, WithinAbs(7033136.608, 1e-3));
    CHECK_THAT(f->positions.front().y_m, WithinAbs(93763.251, 1e-3));
    CHECK_THAT(f->positions.front().z_m, WithinAbs(-776424.039, 1e-3));

    // Midpoint 2019-09-02 09:18:00 UTC: MJD 58728, sod 33480.000000
    bool found_mid = false;
    for (const auto& p : f->positions) {
        if (p.mjd == 58728 && std::abs(p.seconds_of_day - 33480.0) < 1e-6) {
            CHECK_THAT(p.x_m, WithinAbs(-3170712.231, 1e-3));
            CHECK_THAT(p.y_m, WithinAbs(5721230.168, 1e-3));
            CHECK_THAT(p.z_m, WithinAbs(2744701.724, 1e-3));
            found_mid = true;
            break;
        }
    }
    CHECK(found_mid);

    CHECK(f->positions.back().mjd == 58731);
    CHECK_THAT(f->positions.back().seconds_of_day, WithinAbs(0.0, 1e-6));
    CHECK_THAT(f->positions.back().x_m, WithinAbs(-2046328.725, 1e-3));
    CHECK_THAT(f->positions.back().y_m, WithinAbs(-6316693.064, 1e-3));
    CHECK_THAT(f->positions.back().z_m, WithinAbs(2505387.533, 1e-3));
}

TEST_CASE("IOFM-A-052  CPF v1.01 round-trip on LightSail-2 and hand-built v1 fixture, plus strict v2 refusal non-regression",
          "[io][cpf][v1][gate]") {
    auto f1 = read_cpf(slurp_cpf(ODL_LIGHTSAIL2_CPF_190831));
    REQUIRE(f1.has_value());
    auto text2 = write_cpf(*f1);
    REQUIRE(text2.has_value());
    auto f2 = read_cpf(*text2);
    REQUIRE(f2.has_value());
    CHECK(*f1 == *f2);

    const char* kV1Fixture =
        "H1 CPF 1 NXT 2019 8 30 19 7428 lightsail2 note_tok\n"
        "H2 1903629 4202 44420 2019 8 31 0 0 0 2019 9 5 0 0 0 60 1 1 0 0 0\n"
        "H9\n"
        "10 0 58726 0.000000 0 7033136.608 93763.251 -776424.039\n";
    auto g1 = read_cpf(kV1Fixture);
    REQUIRE(g1.has_value());
    CHECK(g1->header1.notes == "note_tok");
    auto gtext = write_cpf(*g1);
    REQUIRE(gtext.has_value());
    auto g2 = read_cpf(*gtext);
    REQUIRE(g2.has_value());
    CHECK(*g1 == *g2);

    // Strict v2 refusal non-regression: 10-token H1 CPF 2 refuses IOFM-F-001.
    auto r_h1 = read_cpf(
        "H1 CPF 2 NXT 2019 8 30 19 7428 lightsail2\n"
        "H2 1903629 4202 44420 2019 8 31 0 0 0 2019 9 5 0 0 0 60 1 1 0 0 0 0\n");
    REQUIRE_FALSE(r_h1.has_value());
    CHECK(r_h1.error().id == "IOFM-F-001");

    auto r_h1_int = read_cpf(
        "H1 CPF 2 NXT 2019 8 30 19 7428 0\n"
        "H2 1903629 4202 44420 2019 8 31 0 0 0 2019 9 5 0 0 0 60 1 1 0 0 0 0\n"
        "H9\n");
    REQUIRE_FALSE(r_h1_int.has_value());
    CHECK(r_h1_int.error().id == "IOFM-F-001");

    // 22-token H2 under H1 CPF 2 refuses IOFM-F-001.
    auto r_h2 = read_cpf(
        "H1 CPF 2 NXT 2019 8 30 19 7428 0 lightsail2\n"
        "H2 1903629 4202 44420 2019 8 31 0 0 0 2019 9 5 0 0 0 60 1 1 0 0 0\n");
    REQUIRE_FALSE(r_h2.has_value());
    CHECK(r_h2.error().id == "IOFM-F-001");

    // Unknown version 3 refuses IOFM-F-001.
    auto r_v3 = read_cpf(
        "H1 CPF 3 NXT 2019 8 30 19 7428 0 lightsail2\n"
        "H2 1903629 4202 44420 2019 8 31 0 0 0 2019 9 5 0 0 0 60 1 1 0 0 0 0\n");
    REQUIRE_FALSE(r_v3.has_value());
    CHECK(r_v3.error().id == "IOFM-F-001");
}
