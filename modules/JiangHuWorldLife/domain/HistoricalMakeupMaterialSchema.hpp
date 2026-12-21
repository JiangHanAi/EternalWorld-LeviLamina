#pragma once
#include <string_view>
namespace eternal::life::detail {
inline constexpr std::string_view historicalMakeupMaterialSchema=R"SQL(
-- Life independently pins the original Commerce parcel and one native admission.
CREATE TABLE historicalMakeupMaterialLinks(
    player TEXT NOT NULL,missedDay INTEGER NOT NULL,
    originalId INTEGER UNIQUE CHECK(originalId>0),
    frozenTerms TEXT NOT NULL UNIQUE CHECK(length(frozenTerms) BETWEEN 1 AND 2048),
    boundAt INTEGER NOT NULL CHECK(boundAt>0),
    PRIMARY KEY(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupDraws(player,missedDay)
) STRICT;
CREATE TABLE historicalMakeupMaterialAdmissions(
    player TEXT NOT NULL,missedDay INTEGER NOT NULL,
    admission TEXT NOT NULL UNIQUE CHECK(length(admission)=32 AND admission NOT GLOB '*[^0-9a-f]*'
                                         AND admission<>'00000000000000000000000000000000'),
    admittedAt INTEGER NOT NULL CHECK(admittedAt>0),
    PRIMARY KEY(player,missedDay),
    FOREIGN KEY(player,missedDay) REFERENCES historicalMakeupMaterialLinks(player,missedDay)
) STRICT;
CREATE TRIGGER historical_makeup_material_link_fixed BEFORE UPDATE ON historicalMakeupMaterialLinks
BEGIN SELECT RAISE(ABORT,'historical makeup original parcel is fixed'); END;
CREATE TRIGGER historical_makeup_material_link_retained BEFORE DELETE ON historicalMakeupMaterialLinks
BEGIN SELECT RAISE(ABORT,'historical makeup original parcel is retained'); END;
CREATE TRIGGER historical_makeup_material_admission_fixed BEFORE UPDATE ON historicalMakeupMaterialAdmissions
BEGIN SELECT RAISE(ABORT,'historical makeup slot admission is fixed'); END;
CREATE TRIGGER historical_makeup_material_admission_retained BEFORE DELETE ON historicalMakeupMaterialAdmissions
BEGIN SELECT RAISE(ABORT,'historical makeup slot admission is retained'); END;
PRAGMA user_version=29;
)SQL";
}
