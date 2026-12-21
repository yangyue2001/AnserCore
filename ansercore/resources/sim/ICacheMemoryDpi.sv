// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

// One outstanding line. An accepted MSHR must get both beats, even across redirects.
module ICacheMemoryDpi(
  input clock, reset, reqValid, respReady,
  input [63:0] offset,
  input [31:0] reqId,
  output reqReady, respValid, last,
  output logic [31:0] respId,
  output logic [255:0] data
);
  import "DPI-C" function void dram_tick();
  import "DPI-C" function byte unsigned memory_request(
    input longint unsigned offset, input int unsigned id, input byte unsigned is_write);
  import "DPI-C" function longint unsigned memory_response(input byte unsigned is_write);
  import "DPI-C" function longint unsigned memory_read(input longint unsigned offset);

  typedef enum {IDLE, REQUEST, WAIT_DATA, FIRST, SECOND} State;
  State state;
  longint unsigned base;
  assign reqReady = state == IDLE;
  assign respValid = state == FIRST || state == SECOND;
  assign last = state == SECOND;

  always @(posedge clock) begin
    longint unsigned response;
    if (reset) begin
      state <= IDLE;
    end else begin
      dram_tick();
      case (state)
        IDLE: if (reqValid) begin
          base <= offset;
          respId <= reqId;
          state <= REQUEST;
        end
        REQUEST: if (memory_request(base, respId, 0) != 0)
          state <= WAIT_DATA;
        WAIT_DATA: begin
          response = memory_response(0);
          if (response[32]) begin
            for (int i = 0; i < 4; i++)
              data[64*i +: 64] <= memory_read(base + 8*i);
            state <= FIRST;
          end
        end
        FIRST: if (respReady) begin
          for (int i = 0; i < 4; i++)
            data[64*i +: 64] <= memory_read(base + 32 + 8*i);
          state <= SECOND;
        end
        SECOND: if (respReady) state <= IDLE;
      endcase
    end
  end
endmodule
