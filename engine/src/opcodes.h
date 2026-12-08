// SCI1 bytecode. The first byte is (opcode << 1) | isByte; isByte selects 1-byte vs 2-byte operands.
#pragma once
#include <cstdint>

namespace jones {

// Real opcode numbers (byte >> 1).
enum Op : uint8_t {
	opBnot = 0x00, opAdd, opSub, opMul, opDiv, opMod, opShr, opShl, opXor, opAnd, opOr, opNeg, opNot,
	opEq, opNe, opGt, opGe, opLt, opLe, opUgt, opUge, opUlt, opUle,          // 0x0d-0x16
	opBt = 0x17, opBnt, opJmp, opLdi, opPush, opPushi, opToss, opDup, opLink, // 0x17-0x1f
	opCall = 0x20, opCallk, opCallb, opCalle, opRet, opSend,                  // 0x20-0x25
	opClass = 0x28, opSelf = 0x2a, opSuper, opRest, opLea, opSelfID,          // 0x28-0x2e
	opPprev = 0x30, opPToa, opATop, opPTos, opSTop, opIpToa, opDpToa, opIpTos, opDpTos, // 0x30-0x38
	opLofsa = 0x39, opLofss, opPush0, opPush1, opPush2, opPushSelf, opLine,   // 0x39-0x3f
	opVarFirst = 0x40, opVarLast = 0x7f                                        // variable load/store/inc/dec
};

// Operand kinds for the disassembler / interpreter.
enum Operand : uint8_t {
	opdNone,
	opdSigned,      // 1 operand, signed, size by isByte bit (jumps, ldi, pushi)
	opdUnsigned,    // 1 operand, unsigned, size by isByte bit
	opdByteOnly,    // 1 operand that is always a single unsigned byte (send, self: argument byte count)
	opdCall,        // signed offset (size by bit) + u8 argc bytes
	opdIdxByte,     // callk/callb: operand (size by bit) + u8 argc bytes
	opdCalle,       // script (size by bit), entry (size by bit), u8 argc bytes
	opdSuper,       // class (size by bit), u8 argc bytes
	opdLea,         // type (size by bit), index (size by bit)
	opdInvalid
};

const char *opName(uint8_t realOp);
Operand opOperands(uint8_t realOp);

} // namespace jones
