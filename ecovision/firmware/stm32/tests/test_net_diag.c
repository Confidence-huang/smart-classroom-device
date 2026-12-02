/* Exercise the EC200U parser with vendor-format replies and incomplete UART input. */
#include "net_diag.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* --- Verify LTE registration and the signed, half-decibel signal values --- */
static void serving_lte(void)
{
    const char sample[] =
        "+QENG: \"servingcell\",\"NOCONN\",\"LTE\",\"FDD\",460,01,5A23565,255,3745,8,3,3,DE10,-90,-16,-60,42,25";
    NetDiagSnapshot diag = {.qeng_supported = true, .mqtt_connected = true,
                            .has_puback = true, .last_puback_tick = 123U};

    assert(NetDiag_ParseServingCell(sample, &diag));
    assert(diag.lte_registered && diag.signal_valid && diag.rsrp_dbm == -90 && diag.rsrq_db == -16);
    assert(diag.sinr_db == -2.5f && diag.mqtt_connected && diag.has_puback && diag.last_puback_tick == 123U);
    assert(NetDiag_ParseServingCell(
        "+QENG: servingcell, CONNECT, LTE, TDD, 460,1,5A,255,3745,8,3,3,DE10,-98,-14,-63,107,25", &diag));
    assert(diag.lte_registered && diag.rsrp_dbm == -98 && diag.sinr_db == 30.0f);
    assert(NetDiag_ParseServingCell(
        "+QENG: servingcell,LIMSRV,LTE,TDD,460,1,5A,255,3745,8,3,3,DE10,-98,-14,-63,7,25", &diag));
    assert(!diag.lte_registered && diag.signal_valid && diag.sinr_db == -20.0f);

    /* Remove everything starting at each comma. No prefix of a full LTE line is a valid sample. */
    char cut[sizeof sample];
    memcpy(cut, sample, sizeof sample);
    for (char *comma = strchr(cut, ','); comma; comma = strchr(comma + 1, ',')) {
        *comma = '\0';
        assert(!NetDiag_ParseServingCell(cut, &diag));
        assert(!diag.lte_registered && !diag.signal_valid);
        *comma = ',';
    }
}

/* --- No service, non-LTE, malformed fields and fallback RSSI --- */
static void unavailable_and_csq(void)
{
    NetDiagSnapshot diag = {.signal_valid = true, .lte_registered = true};
    assert(NetDiag_ParseServingCell("+QENG: \"servingcell\",\"NO SERVICE\"", &diag));
    assert(!diag.signal_valid && !diag.lte_registered);
    assert(NetDiag_ParseServingCell("+QENG: \"servingcell\",\"SEARCH\"", &diag));
    assert(NetDiag_ParseServingCell("+QENG: \"servingcell\",\"LIMSRV\"", &diag));
    assert(NetDiag_ParseServingCell("+QENG: \"servingcell\",\"NOCONN\",\"GSM\",460,00", &diag));
    assert(!diag.signal_valid && !diag.lte_registered);
    assert(!NetDiag_ParseServingCell("+QENG: \"neighbourcell\",\"NOCONN\"", &diag));
    assert(!NetDiag_ParseServingCell("+QENG: servingcell,NOCONN,LTE,FDD,460,,5A,255,3745,8,3,3,DE10,-98,-14,-63,45,25", &diag));
    assert(!NetDiag_ParseServingCell("+QENG: servingcell,NOCONN,LTE,FDD,460,1,5A,255,3745,8,3,3,DE10,-98x,-14,-63,45,25", &diag));
    assert(!NetDiag_ParseServingCell("+QENG: servingcell,NOCONN,LTE,FDD,460,1,5A,255,3745,8,3,3,DE10,-98,-14,-63,-,25", &diag));
    assert(!NetDiag_ParseServingCell("+QENG: servingcell,NOCONN,LTE,FDD,460,1,5A,255,3745,8,3,3,DE10,-98,-14,-63,999999999999,25", &diag));

    assert(NetDiag_ParseCsq("+CSQ: 20, 99", &diag) && diag.csq_rssi == 20U);
    assert(NetDiag_ParseCsq("+CSQ: 0,0", &diag) && diag.csq_rssi == 0U);
    assert(NetDiag_ParseCsq("+CSQ: 31,7", &diag) && diag.csq_rssi == 31U);
    assert(NetDiag_ParseCsq("+CSQ: 99,99", &diag) && diag.csq_rssi == NET_DIAG_CSQ_UNKNOWN);
    assert(!NetDiag_ParseCsq("+CSQ: 32,0", &diag) && diag.csq_rssi == NET_DIAG_CSQ_UNKNOWN);
    assert(!NetDiag_ParseCsq("+CSQ: 20,9", &diag));
    assert(!NetDiag_ParseCsq("+CSQ: 20,", &diag));
    assert(!NetDiag_ParseCsq("+CSQ: 20,2,0", &diag));
    assert(!NetDiag_ParseCsq("+CSQ: 20,2a", &diag));
}

int main(void)
{
    serving_lte();
    unavailable_and_csq();
    puts("PASS: EC200U serving-cell LTE/SINR, no service, malformed/truncated lines and CSQ");
    return 0;
}
