#include "ipc.h"

#include <cbv2g/exi_v2gtp.h>
#include <cbv2g/iso_2/iso2_msgDefDecoder.h>
#include <cbv2g/iso_2/iso2_msgDefEncoder.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const uint8_t new_session[iso2_sessionIDType_BYTES_SIZE] = {0};
static const uint8_t station_session[iso2_sessionIDType_BYTES_SIZE] = {0x43, 0x43, 0x51, 0x4e, 0x58, 0, 0, 1};
static const uint8_t vehicle_id[] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
static const char station_id[] = "DE*CCR*E0001";
static const char meter_id[] = "CHARGECORE-SIM";

enum phase { IDLE, READY, CHARGING, STOPPED };
enum { SCHEDULE_ID = 1, SIMULATED_WH_PER_TICK = 32 };

struct station {
    enum phase phase;
    uint64_t energy_wh;
};

static void set_session(struct iso2_exiDocument *document, const uint8_t *id)
{
    document->V2G_Message.Header.SessionID.bytesLen = sizeof(station_session);
    memcpy(document->V2G_Message.Header.SessionID.bytes, id, sizeof(station_session));
}

static int has_session(const struct iso2_exiDocument *document, const uint8_t *id)
{
    return document->V2G_Message.Header.SessionID.bytesLen == sizeof(station_session) &&
           memcmp(document->V2G_Message.Header.SessionID.bytes, id, sizeof(station_session)) == 0;
}

static int encode_frame(struct iso2_exiDocument *document, struct frame *frame)
{
    exi_bitstream_t stream;
    memset(frame, 0, sizeof(*frame));
    exi_bitstream_init(&stream, frame->data, sizeof(frame->data), V2GTP_HEADER_LENGTH, NULL);
    const int error = encode_iso2_exiDocument(&stream, document);
    const size_t length = exi_bitstream_get_length(&stream);
    if (error != 0 || length == 0 || length > sizeof(frame->data) - V2GTP_HEADER_LENGTH) {
        fprintf(stderr, "EXI encode failed (%d)\n", error);
        return -1;
    }
    V2GTP_WriteHeader(frame->data, (uint32_t)length);
    frame->length = (uint32_t)length + V2GTP_HEADER_LENGTH;
    return 0;
}

static int decode_frame(struct frame *frame, struct iso2_exiDocument *document)
{
    uint32_t length;
    if (frame->length <= V2GTP_HEADER_LENGTH || frame->length > sizeof(frame->data) ||
        V2GTP_ReadHeader(frame->data, &length) != 0 || length != frame->length - V2GTP_HEADER_LENGTH) {
        fputs("Invalid V2GTP frame\n", stderr);
        return -1;
    }

    exi_bitstream_t stream;
    memset(document, 0, sizeof(*document));
    exi_bitstream_init(&stream, frame->data, frame->length, V2GTP_HEADER_LENGTH, NULL);
    const int error = decode_iso2_exiDocument(&stream, document);
    if (error != 0 || exi_bitstream_get_length(&stream) != length) {
        fprintf(stderr, "EXI decode failed or did not consume the frame (%d)\n", error);
        return -1;
    }
    return 0;
}

static int station_response(void *context, struct frame *request, struct frame *reply)
{
    struct station *station = context;
    struct iso2_exiDocument incoming;
    struct iso2_exiDocument outgoing = {0};

    if (decode_frame(request, &incoming) != 0) {
        return -1;
    }

    const struct iso2_BodyType *input = &incoming.V2G_Message.Body;
    struct iso2_BodyType *output = &outgoing.V2G_Message.Body;
    int finished = 0;
    iso2_responseCodeType code = has_session(&incoming, station_session)
        ? iso2_responseCodeType_OK : iso2_responseCodeType_FAILED_UnknownSession;

    set_session(&outgoing, incoming.V2G_Message.Header.SessionID.bytes);
    if (input->SessionSetupReq_isUsed) {
        struct iso2_SessionSetupResType *setup = &output->SessionSetupRes;
        output->SessionSetupRes_isUsed = 1;
        memcpy(setup->EVSEID.characters, station_id, sizeof(station_id) - 1);
        setup->EVSEID.charactersLen = sizeof(station_id) - 1;
        if (station->phase == IDLE && has_session(&incoming, new_session) &&
            input->SessionSetupReq.EVCCID.bytesLen == sizeof(vehicle_id)) {
            code = iso2_responseCodeType_OK_NewSessionEstablished;
            set_session(&outgoing, station_session);
            station->phase = READY;
        } else {
            code = iso2_responseCodeType_FAILED_SequenceError;
        }
        setup->ResponseCode = code;
    } else if (input->PowerDeliveryReq_isUsed) {
        const struct iso2_PowerDeliveryReqType *power = &input->PowerDeliveryReq;
        output->PowerDeliveryRes_isUsed = 1;
        output->PowerDeliveryRes.AC_EVSEStatus_isUsed = 1;
        if (code == iso2_responseCodeType_OK) {
            if (power->SAScheduleTupleID == SCHEDULE_ID &&
                power->ChargeProgress == iso2_chargeProgressType_Start && station->phase == READY) {
                station->phase = CHARGING;
            } else if (power->SAScheduleTupleID == SCHEDULE_ID &&
                       power->ChargeProgress == iso2_chargeProgressType_Stop && station->phase == CHARGING) {
                station->phase = STOPPED;
            } else {
                code = iso2_responseCodeType_FAILED_SequenceError;
            }
        }
        output->PowerDeliveryRes.ResponseCode = code;
    } else if (input->ChargingStatusReq_isUsed) {
        struct iso2_ChargingStatusResType *status = &output->ChargingStatusRes;
        output->ChargingStatusRes_isUsed = 1;
        status->SAScheduleTupleID = SCHEDULE_ID;
        memcpy(status->EVSEID.characters, station_id, sizeof(station_id) - 1);
        status->EVSEID.charactersLen = sizeof(station_id) - 1;
        if (code == iso2_responseCodeType_OK && station->phase == CHARGING) {
            station->energy_wh += SIMULATED_WH_PER_TICK;
            status->MeterInfo_isUsed = 1;
            memcpy(status->MeterInfo.MeterID.characters, meter_id, sizeof(meter_id) - 1);
            status->MeterInfo.MeterID.charactersLen = sizeof(meter_id) - 1;
            status->MeterInfo.MeterReading_isUsed = 1;
            status->MeterInfo.MeterReading = station->energy_wh;
        } else if (code == iso2_responseCodeType_OK) {
            code = iso2_responseCodeType_FAILED_SequenceError;
        }
        status->ResponseCode = code;
    } else if (input->SessionStopReq_isUsed) {
        output->SessionStopRes_isUsed = 1;
        if (code == iso2_responseCodeType_OK) {
            finished = station->phase == STOPPED &&
                       input->SessionStopReq.ChargingSession == iso2_chargingSessionType_Terminate;
            if (!finished) {
                code = iso2_responseCodeType_FAILED_SequenceError;
            }
        }
        output->SessionStopRes.ResponseCode = code;
    } else {
        fputs("Unsupported ISO 15118-2 message in this demo\n", stderr);
        return -1;
    }

    return encode_frame(&outgoing, reply) == 0 ? finished : -1;
}

static int exchange(int connection, struct iso2_exiDocument *message, const char *step)
{
    struct frame request;
    struct frame reply;
    if (encode_frame(message, &request) != 0 || ipc_exchange(connection, &request, &reply) != 0 ||
        decode_frame(&reply, message) != 0) {
        fprintf(stderr, "%s: request/reply failed\n", step);
        return -1;
    }
    printf("%-23s EXI/V2GTP %u bytes out, %u bytes back\n", step, request.length, reply.length);
    return 0;
}

static int change_power(int connection, iso2_chargeProgressType progress, const char *label)
{
    struct iso2_exiDocument message = {0};
    struct iso2_BodyType *body = &message.V2G_Message.Body;
    set_session(&message, station_session);
    body->PowerDeliveryReq_isUsed = 1;
    body->PowerDeliveryReq.ChargeProgress = progress;
    body->PowerDeliveryReq.SAScheduleTupleID = SCHEDULE_ID;
    return exchange(connection, &message, label) == 0 && has_session(&message, station_session) &&
           body->PowerDeliveryRes_isUsed && body->PowerDeliveryRes.ResponseCode == iso2_responseCodeType_OK;
}

static int check_meter(int connection, const uint8_t *id, iso2_responseCodeType expected, uint64_t expected_wh)
{
    struct iso2_exiDocument message = {0};
    struct iso2_BodyType *body = &message.V2G_Message.Body;
    set_session(&message, id);
    body->ChargingStatusReq_isUsed = 1;
    if (exchange(connection, &message, "ChargingStatus") != 0 || !has_session(&message, id) ||
        !body->ChargingStatusRes_isUsed || body->ChargingStatusRes.ResponseCode != expected) {
        return 0;
    }
    const struct iso2_ChargingStatusResType *status = &body->ChargingStatusRes;
    if (expected != iso2_responseCodeType_OK) {
        puts(expected == iso2_responseCodeType_FAILED_UnknownSession
                 ? "  Rejected an unknown session ID"
                 : "  Rejected metering before power delivery");
        return !status->MeterInfo_isUsed;
    }

    printf("  Simulated meter: %" PRIu64 " Wh\n", status->MeterInfo.MeterReading);
    return status->MeterInfo_isUsed && status->MeterInfo.MeterReading_isUsed &&
           status->MeterInfo.MeterReading == expected_wh;
}

static int simulate_vehicle(int connection)
{
    struct iso2_exiDocument message = {0};
    struct iso2_BodyType *body = &message.V2G_Message.Body;
    set_session(&message, new_session);
    body->SessionSetupReq_isUsed = 1;
    memcpy(body->SessionSetupReq.EVCCID.bytes, vehicle_id, sizeof(vehicle_id));
    body->SessionSetupReq.EVCCID.bytesLen = sizeof(vehicle_id);

    if (exchange(connection, &message, "SessionSetup") != 0 || !has_session(&message, station_session) ||
        !body->SessionSetupRes_isUsed ||
        body->SessionSetupRes.ResponseCode != iso2_responseCodeType_OK_NewSessionEstablished ||
        !check_meter(connection, station_session, iso2_responseCodeType_FAILED_SequenceError, 0) ||
        !change_power(connection, iso2_chargeProgressType_Start, "PowerDelivery (start)") ||
        !check_meter(connection, new_session, iso2_responseCodeType_FAILED_UnknownSession, 0) ||
        !check_meter(connection, station_session, iso2_responseCodeType_OK, 32) ||
        !check_meter(connection, station_session, iso2_responseCodeType_OK, 64) ||
        !change_power(connection, iso2_chargeProgressType_Stop, "PowerDelivery (stop)")) {
        fputs("Vehicle received an unexpected charging response\n", stderr);
        return -1;
    }

    memset(&message, 0, sizeof(message));
    set_session(&message, station_session);
    body->SessionStopReq_isUsed = 1;
    body->SessionStopReq.ChargingSession = iso2_chargingSessionType_Terminate;
    return exchange(connection, &message, "SessionStop") == 0 && has_session(&message, station_session) &&
           body->SessionStopRes_isUsed && body->SessionStopRes.ResponseCode == iso2_responseCodeType_OK ? 0 : -1;
}

int main(void)
{
    struct station station = {0};
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("ChargeCore | Transport: %s\n", ipc_name());
    puts("EVerest cbv2g | ISO 15118-2 message subset | Simulated AC charging");
    alarm(12);
    if (ipc_run(&station, station_response, simulate_vehicle) != 0 ||
        station.phase != STOPPED || station.energy_wh != 64) {
        fputs("FAIL: charging session did not complete\n", stderr);
        return EXIT_FAILURE;
    }

    printf("PASS: session closed; delivered %" PRIu64 " Wh (simulated)\n", station.energy_wh);
    return EXIT_SUCCESS;
}
