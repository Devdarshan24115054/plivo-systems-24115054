# NOTES.md

## Design
Forward Error Correction (FEC) with 1-packet redundancy. Each packet carries
the current audio frame plus the previous frame. If any single packet is lost,
the next packet's FEC payload recovers it instantly — no retransmission needed.

## Why FEC over ARQ
Retransmissions (ARQ) require a round-trip through the hostile relay. At
20ms/frame, a single RTT (~10-60ms) means 1-3 missed playout deadlines. FEC
recovers in zero time because the repair data travels with the next packet.

## Bandwidth Budget
Raw stream: 164 bytes/frame. Our packets: 328 bytes/frame (2x). This exactly
meets the 2.0x overhead cap while providing single-loss recovery.

## Playout Delay
Grade at **delay_ms = 40**. At 40ms: covers typical jitter (5-30ms) plus one
frame interval (20ms) for FEC recovery. Lower delays risk deadline misses on
burst losses or delay spikes.

## What Breaks It
1. Burst losses > 1 consecutive packet: FEC can only recover single losses.
2. Very low delay (< 30ms): Not enough time for delayed packets.
3. High corruption rate: Checksum failures discard both primary and FEC.
