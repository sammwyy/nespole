#include "nes/mapper_registry.hpp"
#include "nes/board.hpp"

#include <vector>

namespace nespole::nes {

std::span<const MapperRegistration> nrom_registrations();
std::span<const MapperRegistration> mmc1_registrations();
std::span<const MapperRegistration> uxrom_registrations();
std::span<const MapperRegistration> camerica_registrations();
std::span<const MapperRegistration> homebrew_peripheral_registrations();
std::span<const MapperRegistration> cnrom_registrations();
std::span<const MapperRegistration> mmc3_registrations();
std::span<const MapperRegistration> front_fareast_registrations();
std::span<const MapperRegistration> mmc3_board_registrations();
std::span<const MapperRegistration> mmc3_xplosion_registrations();
std::span<const MapperRegistration> mmc3_k3033_registrations();
std::span<const MapperRegistration> mmc3_bs110_registrations();
std::span<const MapperRegistration> mmc3_k3102_registrations();
std::span<const MapperRegistration> mmc3_coolx_registrations();
std::span<const MapperRegistration> jy_outer_latch_registrations();
std::span<const MapperRegistration> jy_mmc3_vrc4_registrations();
std::span<const MapperRegistration> jy_vrc2_mmc1_registrations();
std::span<const MapperRegistration> pirate_mmc3_outer_registrations();
std::span<const MapperRegistration> mmc3_k3006_registrations();
std::span<const MapperRegistration> waixing_mmc3_registrations();
std::span<const MapperRegistration> waixing_latch_registrations();
std::span<const MapperRegistration> kasheng_mmc3_registrations();
std::span<const MapperRegistration> mrcm_mmc3_registrations();
std::span<const MapperRegistration> pirate_mmc3_registrations();
std::span<const MapperRegistration> aa6023_registrations();
std::span<const MapperRegistration> smd172b_registrations();
std::span<const MapperRegistration> mmc5_registrations();
std::span<const MapperRegistration> axrom_registrations();
std::span<const MapperRegistration> mmc2_mmc4_registrations();
std::span<const MapperRegistration> vrc6_registrations();
std::span<const MapperRegistration> vrc7_registrations();
std::span<const MapperRegistration> jaleco_registrations();
std::span<const MapperRegistration> bandai_registrations();
std::span<const MapperRegistration> daou_registrations();
std::span<const MapperRegistration> gxrom_registrations();
std::span<const MapperRegistration> cne_registrations();
std::span<const MapperRegistration> ave_registrations();
std::span<const MapperRegistration> bandai_discrete_registrations();
std::span<const MapperRegistration> cprom_registrations();
std::span<const MapperRegistration> irem_registrations();
std::span<const MapperRegistration> fds_port_registrations();
std::span<const MapperRegistration> ntdec_registrations();
std::span<const MapperRegistration> sunsoft_registrations();
std::span<const MapperRegistration> sunsoft_fme7_registrations();
std::span<const MapperRegistration> namco163_registrations();
std::span<const MapperRegistration> vrc1_registrations();
std::span<const MapperRegistration> vrc2_vrc4_registrations();
std::span<const MapperRegistration> vrc3_registrations();
std::span<const MapperRegistration> vs_unisystem_registrations();
std::span<const MapperRegistration> taito_registrations();
std::span<const MapperRegistration> taito_x1_registrations();
std::span<const MapperRegistration> rambo1_registrations();
std::span<const MapperRegistration> namco108_registrations();
std::span<const MapperRegistration> namco175_340_registrations();
std::span<const MapperRegistration> vrc_regional_registrations();
std::span<const MapperRegistration> pirate_timer_registrations();
std::span<const MapperRegistration> city_fighter_registrations();
std::span<const MapperRegistration> drip_game_registrations();
std::span<const MapperRegistration> sealie_registrations();
std::span<const MapperRegistration> unrom512_registrations();
std::span<const MapperRegistration> gtrom_registrations();
std::span<const MapperRegistration> impact_soft_registrations();
std::span<const MapperRegistration> homebrew_multicart_registrations();
std::span<const MapperRegistration> coolgirl_registrations();
std::span<const MapperRegistration> kaiser_fds_registrations();
std::span<const MapperRegistration> multiport_fds_registrations();
std::span<const MapperRegistration> whirlwind_manu_registrations();
std::span<const MapperRegistration> sachen_8259_registrations();
std::span<const MapperRegistration> sachen_expansion_registrations();
std::span<const MapperRegistration> sachen_high_latch_registrations();
std::span<const MapperRegistration> sachen_74ls374n_registrations();
std::span<const MapperRegistration> sachen_later_registrations();
std::span<const MapperRegistration> action53_registrations();
std::span<const MapperRegistration> nsf_cart_registrations();
std::span<const MapperRegistration> magic_floor_registrations();
std::span<const MapperRegistration> farid_unrom_registrations();
std::span<const MapperRegistration> discrete_multicart_registrations();
std::span<const MapperRegistration> reset_multicart_registrations();
std::span<const MapperRegistration> rcm_multicart_registrations();
std::span<const MapperRegistration> k3017_multicart_registrations();
std::span<const MapperRegistration> kn35a_multicart_registrations();
std::span<const MapperRegistration> littlecom_multicart_registrations();
std::span<const MapperRegistration> supervision_multicart_registrations();
std::span<const MapperRegistration> bootleg_latch_registrations();
std::span<const MapperRegistration> bootleg_asic_registrations();
std::span<const MapperRegistration> dreamtech_registrations();
std::span<const MapperRegistration> subor_registrations();
std::span<const MapperRegistration> realtec_registrations();
std::span<const MapperRegistration> rcm_registrations();
std::span<const MapperRegistration> jy_asic_registrations();
std::span<const MapperRegistration> cony_registrations();
std::span<const MapperRegistration> super_fighter_registrations();
std::span<const MapperRegistration> sugar_softec_registrations();
std::span<const MapperRegistration> zemina_registrations();
std::span<const MapperRegistration> game_doctor_registrations();
std::span<const MapperRegistration> racermate_registrations();
std::span<const MapperRegistration> waixing_nanjing_registrations();
std::span<const MapperRegistration> educational_registrations();
std::span<const MapperRegistration> supertone_registrations();
std::span<const MapperRegistration> golden_multicart_registrations();
std::span<const MapperRegistration> address_latch_multicart_registrations();
std::span<const MapperRegistration> active_enterprises_registrations();
std::span<const MapperRegistration> own_latch_registrations();
std::span<const MapperRegistration> super_game_mega_registrations();
std::span<const MapperRegistration> bmc_outer_latch_registrations();
std::span<const MapperRegistration> bmc_411120_registrations();
std::span<const MapperRegistration> bmc_ws_registrations();
std::span<const MapperRegistration> bmc_9999999_registrations();
std::span<const MapperRegistration> outer_latch_multicart_registrations();
std::span<const MapperRegistration> sb5013_registrations();
std::span<const MapperRegistration> n49c300_registrations();
std::span<const MapperRegistration> txc_registrations();
std::span<const MapperRegistration> late_outer_latch_registrations();
std::span<const MapperRegistration> blazepro_registrations();
std::span<const MapperRegistration> kkachi_registrations();
std::span<const MapperRegistration> jy043_registrations();
std::span<const MapperRegistration> bitcorp_registrations();
std::span<const MapperRegistration> milowork_registrations();
std::span<const MapperRegistration> onebus_registrations();
std::span<const MapperRegistration> pirate_mmc1_outer_registrations();

std::span<const MapperRegistration> mapper_registry() {
    static const auto entries = [] {
        std::vector<MapperRegistration> result;
        for (auto family : {nrom_registrations, mmc1_registrations, uxrom_registrations, camerica_registrations,
                            homebrew_peripheral_registrations,
                            cnrom_registrations, mmc3_registrations, front_fareast_registrations,
                            mmc3_board_registrations, waixing_mmc3_registrations, waixing_latch_registrations,
                            mmc3_xplosion_registrations, mmc3_k3033_registrations,
                            mmc3_bs110_registrations, mmc3_k3102_registrations,
                            mmc3_coolx_registrations, jy_outer_latch_registrations,
                            jy_mmc3_vrc4_registrations, jy_vrc2_mmc1_registrations,
                            pirate_mmc3_outer_registrations, mrcm_mmc3_registrations,
                            mmc3_k3006_registrations,
                            axrom_registrations, kasheng_mmc3_registrations, pirate_mmc3_registrations,
                            aa6023_registrations, smd172b_registrations,
                            mmc2_mmc4_registrations, vrc6_registrations, vrc7_registrations, gxrom_registrations,
                            cne_registrations,
                            bandai_discrete_registrations,
                            irem_registrations, fds_port_registrations, ntdec_registrations,
                            cprom_registrations, sunsoft_registrations,
                            sunsoft_fme7_registrations, namco163_registrations,
                            ave_registrations,
                            vrc1_registrations, vrc2_vrc4_registrations, vrc3_registrations, mmc5_registrations,
                            taito_registrations, taito_x1_registrations, vs_unisystem_registrations,
                            jaleco_registrations, rambo1_registrations, namco108_registrations,
                            namco175_340_registrations, vrc_regional_registrations, sealie_registrations,
                            pirate_timer_registrations,
                            city_fighter_registrations, drip_game_registrations,
                            unrom512_registrations, gtrom_registrations, kaiser_fds_registrations,
                            multiport_fds_registrations, whirlwind_manu_registrations, impact_soft_registrations,
                            homebrew_multicart_registrations, coolgirl_registrations,
                            sachen_8259_registrations, sachen_expansion_registrations,
                            sachen_high_latch_registrations, sachen_74ls374n_registrations,
                            sachen_later_registrations,
                            golden_multicart_registrations,
                            action53_registrations, nsf_cart_registrations, magic_floor_registrations,
                            farid_unrom_registrations, discrete_multicart_registrations,
                            reset_multicart_registrations, realtec_registrations, rcm_registrations,
                            rcm_multicart_registrations,
                            k3017_multicart_registrations,
                            kn35a_multicart_registrations,
                            littlecom_multicart_registrations,
                            supervision_multicart_registrations,
                            bootleg_latch_registrations,
                            bootleg_asic_registrations,
                            dreamtech_registrations,
                            subor_registrations,
                            bandai_registrations, daou_registrations, jy_asic_registrations,
                            cony_registrations, super_fighter_registrations, sugar_softec_registrations,
                            zemina_registrations,
                            game_doctor_registrations, waixing_nanjing_registrations, educational_registrations,
                            supertone_registrations, racermate_registrations,
                            address_latch_multicart_registrations, active_enterprises_registrations,
                            bmc_outer_latch_registrations,
                            bmc_411120_registrations, bmc_ws_registrations, bmc_9999999_registrations,
                            outer_latch_multicart_registrations, own_latch_registrations, super_game_mega_registrations,
                            sb5013_registrations, n49c300_registrations, txc_registrations,
                            late_outer_latch_registrations, blazepro_registrations, kkachi_registrations,
                            jy043_registrations, bitcorp_registrations, milowork_registrations,
                            onebus_registrations, pirate_mmc1_outer_registrations}) {
            const auto entries = family();
            result.insert(result.end(), entries.begin(), entries.end());
        }
        return result;
    }();
    return entries;
}

const MapperRegistration* find_mapper(MapperKey key) {
    for (const auto& entry : mapper_registry())
        if (entry.key == key) return &entry;
    return nullptr;
}

std::unique_ptr<Mapper> create_mapper(const RomHeader& header, std::string& error) {
    // iNES has no submapper. NES 2.0 IDs (including 0) require an explicit entry.
    const MapperKey key{header.mapper, header.format == RomFormat::Nes2 ? header.submapper : 0};
    if (const auto* entry = find_mapper(key)) {
        auto normalized = header;
        normalized.submapper = key.submapper;
        error.clear();
        return entry->factory(normalized);
    }
    error = "Unsupported NES mapper " + std::to_string(key.mapper);
    if (key.submapper) error += " submapper " + std::to_string(key.submapper);
    return {};
}

}
