"""C text of one instruction, with the general registers left open.

The lifter does not write `c->x[3]` into its C but a slot: a character of a private-use area that stands for the register and
says whether the C reads or writes it. So a pass sees the registers of an instruction without parsing C, and can put a local
variable in their place, while the code that writes C stays plain f-strings. plain() fills the slots with the fields of the
Cpu (runtime/cpu.h).

Expressions are of type uint64_t, or uint32_t for a W register, unless they say otherwise.
"""
import re

SP = 31                          # its number among the slots; ZR has none, it is the constant 0
READ, WRITE = 0xE000, 0xE020     # the first slot of each kind
FIELDS = [f'c->x[{r}]' for r in range(31)] + ['c->sp']
SLOT = re.compile('[\ue000-\ue03f]')
_FILL = {chr(first + r): field for first in (READ, WRITE) for r, field in enumerate(FIELDS)}

CONDITIONS = 'EQ', 'NE', 'CS', 'CC', 'MI', 'PL', 'VS', 'VC', 'HI', 'LS', 'GE', 'LT', 'GT', 'LE'


def plain(text):
    """text with the Cpu's fields in the slots."""
    return SLOT.sub(lambda slot: _FILL[slot[0]], text)


def number(v):
    return f'0x{v:x}ull'


def x_or_sp(r):
    """The value of a 64-bit register where number 31 is SP."""
    return chr(READ + r)


def x(r):
    """The value of a 64-bit register where number 31 is ZR."""
    return chr(READ + r) if r != 31 else '0ull'


def w(r):
    return '(uint32_t)' + chr(READ + r) if r != 31 else '0u'


def w_or_sp(r):
    return '(uint32_t)' + chr(READ + r)


def general(sf, r):
    """A register operand of 64 bits, or 32 without sf."""
    return x(r) if sf else w(r)


def set_x_or_sp(r, value):
    """The statement that writes a 64-bit register where number 31 is SP."""
    return f'{chr(WRITE + r)} = {value};'


def set_general(sf, r, value, sp=False):
    """The statement that writes a register; a 32-bit write clears the upper half. sp: number 31 is SP, not ZR."""
    if r == 31 and not sp:
        return f'(void)({value});'
    return set_x_or_sp(r, f'({"uint64_t" if sf else "uint32_t"})({value})')


def plus(base, offset):
    """base plus a number that may be negative."""
    return f'{base} + {offset}' if offset >= 0 else f'{base} - {-offset}'


EXTEND = '(uint64_t)(uint8_t)', '(uint64_t)(uint16_t)', '(uint64_t)(uint32_t)', '', \
         '(uint64_t)(int64_t)(int8_t)', '(uint64_t)(int64_t)(int16_t)', '(uint64_t)(int64_t)(int32_t)', ''


def extended(r, option, shift):
    """The extended register operand: UXTB, UXTH, UXTW, UXTX, SXTB, SXTH, SXTW or SXTX of r, shifted left."""
    value = EXTEND[option] + x(r)
    return f'({value} << {shift})' if shift else value


def condition(cond):
    """The condition of a B.cond, CSEL or the like on the flags; AL and NV always hold."""
    return f'COND_{CONDITIONS[cond]}(c)' if cond < 14 else '1'
