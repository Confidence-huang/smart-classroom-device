/* Decode serving-cell and CSQ lines before sharing RF measurements with the LCD. */
#include "net_diag.h"
#include <stddef.h>    /* Field lengths use size_t. */
#include <stdlib.h>    /* strtol stops at the field delimiter. */
#include <string.h>    /* Compare bounded spans without copying modem lines. */

typedef struct {
    const char *start;
    size_t length;
} Field;

/* --- Walk one comma-separated AT field ---
 * The fields used here contain no embedded comma. Strip one optional pair of quotes. */
static bool next_field(const char **rest, Field *field)
{
    if (*rest == NULL) return false;                      /* The previous field ended the line. */

    const char *start = *rest;
    while (*start == ' ' || *start == '\t') ++start;
    const char *end = strchr(start, ',');
    *rest = end ? end + 1 : NULL;                         /* A trailing comma leaves an empty field. */
    if (!end) end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) --end;

    if (end > start && *start == '"' && end[-1] == '"') {
        ++start;
        --end;
    }
    if (end <= start || memchr(start, '"', (size_t)(end - start))) return false;

    *field = (Field){start, (size_t)(end - start)};
    return true;
}

/* --- Match modem labels and range-check numeric fields --- */
static bool is_field(Field field, const char *word)
{
    return field.length == strlen(word) && memcmp(field.start, word, field.length) == 0;
}

static bool read_number(Field field, long low, long high, long *value)
{
    char *end;
    const long number = strtol(field.start, &end, 10);
    /* Require digits in this field and reject partial parses such as "-98DBM". */
    if (end == field.start || end != field.start + field.length || number < low || number > high) return false;
    *value = number;
    return true;
}

/* --- Decode EC200U serving-cell state and LTE measurements ---
 * QuecCell Application Note V1.3 places RSRP, RSRQ, RSSI, SINR and SRXLEV after TAC. */
bool NetDiag_ParseServingCell(const char *line, NetDiagSnapshot *out)
{
    out->lte_registered = false;  /* Never reuse an earlier LTE measurement after a bad line. */
    out->signal_valid = false;
    const char prefix[] = "+QENG:";
    if (!line || strncmp(line, prefix, sizeof prefix - 1U) != 0) return false;

    const char *rest = line + sizeof prefix - 1U;
    Field field;
    if (!next_field(&rest, &field) || !is_field(field, "servingcell") ||
        !next_field(&rest, &field)) return false;
    if (is_field(field, "SEARCH") || is_field(field, "NO SERVICE")) return rest == NULL;
    const bool limited = is_field(field, "LIMSRV");
    if (limited && !rest) return true;    /* Camped without a network registration. */
    if (!limited && !is_field(field, "NOCONN") && !is_field(field, "CONNECT")) return false;

    if (!next_field(&rest, &field)) return false;
    if (is_field(field, "GSM") || is_field(field, "WCDMA")) return true; /* CSQ can still help. */
    if (!is_field(field, "LTE") || !next_field(&rest, &field) ||
        (!is_field(field, "FDD") && !is_field(field, "TDD"))) return false;

    /* MCC, MNC, cell ID, PCI, EARFCN, band, UL/DL bandwidth and TAC precede RF metrics. */
    for (unsigned i = 0; i < 9U; ++i) {
        if (!next_field(&rest, &field)) return false;
    }

    long rsrp, rsrq, sinr, unused;
    if (!next_field(&rest, &field) || !read_number(field, -160L, -30L, &rsrp) ||
        !next_field(&rest, &field) || !read_number(field, -40L, 0L, &rsrq) ||
        !next_field(&rest, &field) || (!is_field(field, "-") && !read_number(field, -160L, 0L, &unused)) ||
        !next_field(&rest, &field) || !read_number(field, 7L, 107L, &sinr) ||
        !next_field(&rest, &field) || (!is_field(field, "-") && !read_number(field, -255L, 255L, &unused)) ||
        rest) return false; /* Require the RSSI and SRXLEV slots even though the LCD doesn't use them. */

    out->lte_registered = !limited;
    out->signal_valid = true;
    out->rsrp_dbm = (int16_t)rsrp;
    out->rsrq_db = (int16_t)rsrq;
    out->sinr_db = (float)(sinr - 47L) / 2.0f;    /* Module code X represents X/2 - 23.5 dB. */
    return true;
}

/* --- Decode fallback RSSI ---
 * Validate both CSQ fields but keep only RSSI. 99 is a valid response with no reading. */
bool NetDiag_ParseCsq(const char *line, NetDiagSnapshot *out)
{
    out->csq_rssi = NET_DIAG_CSQ_UNKNOWN;
    const char prefix[] = "+CSQ:";
    if (!line || strncmp(line, prefix, sizeof prefix - 1U) != 0) return false;

    const char *rest = line + sizeof prefix - 1U;
    Field field;
    long rssi, ber;
    if (!next_field(&rest, &field) || !read_number(field, 0L, NET_DIAG_CSQ_UNKNOWN, &rssi) ||
        !next_field(&rest, &field) || !read_number(field, 0L, 99L, &ber) || rest ||
        (rssi > 31L && rssi != NET_DIAG_CSQ_UNKNOWN) || (ber > 7L && ber != 99L)) return false;

    out->csq_rssi = (uint8_t)rssi;
    return true;
}
