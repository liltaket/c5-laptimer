// Test adapter only: compile with the unmodified public client's three files.
// No third-party implementation is copied into the production firmware.
using System;
using System.Collections.Generic;
using System.Text.Json;
using LapRF;

internal static class Program
{
    private static int Main(string[] args)
    {
        var client = new LapRFProtocol();
        if (args.Length == 2 && args[0] == "passing")
        {
            byte[] bytes = Convert.FromHexString(args[1]);
            client.processBytes(bytes, bytes.Length);
            int count = client.getPassingRecordCount();
            var records = new List<object>();
            for (int i = 0; i < count; ++i)
            {
                PassingRecord record = client.getNextPassingRecord();
                records.Add(new { pilot = record.pilotId, time = record.rtcTime,
                                  number = record.passingNumber });
            }
            Console.WriteLine(JsonSerializer.Serialize(records));
            return 0;
        }
        if (args.Length == 2 && args[0] == "status")
        {
            byte[] bytes = Convert.FromHexString(args[1]);
            client.processBytes(bytes, bytes.Length);
            var rssi = new float[8];
            for (int i = 0; i < rssi.Length; ++i)
                rssi[i] = client.getRssiPerSlot(i + 1).lastRssi;
            Console.WriteLine(JsonSerializer.Serialize(rssi));
            return 0;
        }

        var packets = new Dictionary<string, string>();
        packets["read_rf"] = Convert.ToHexString(client.requestRFSetup().ToArray());
        packets["set_f4"] = Convert.ToHexString(client.setPilotSlot(1, true, 5800).ToArray());
        packets["status_100ms"] = Convert.ToHexString(client.setStatusMessageInterval(100).ToArray());
        packets["rssi_200ms"] = Convert.ToHexString(client.setRSSIPacketRate(200).ToArray());
        packets["clock"] = Convert.ToHexString(client.requestRTCTime().ToArray());

        client.prepare_sendable_packet(LapRFProtocol.laprf_type_of_record.LAPRF_TOR_SETTINGS);
        client.append_field_of_record_u32(0x26, 1000);
        packets["min_lap_1000ms"] = Convert.ToHexString(client.finalize_sendable_packet().ToArray());
        client.prepare_sendable_packet(LapRFProtocol.laprf_type_of_record.LAPRF_TOR_SETTINGS);
        client.append_field_of_record_u8(0x25, 1);
        packets["save"] = Convert.ToHexString(client.finalize_sendable_packet().ToArray());
        foreach (byte state in new byte[] { 0, 1, 2 })
        {
            client.prepare_sendable_packet(LapRFProtocol.laprf_type_of_record.LAPRF_TOR_STATE_CONTROL);
            client.append_field_of_record_u8(0x20, state);
            packets["state_" + state] = Convert.ToHexString(client.finalize_sendable_packet().ToArray());
        }
        Console.WriteLine(JsonSerializer.Serialize(packets));
        return 0;
    }
}
