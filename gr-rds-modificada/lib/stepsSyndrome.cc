#include <iostream>
#include <bitset>

const unsigned long POLY = 0x5B9;
const unsigned char PLEN = 10;

unsigned int calc_syndrome(unsigned long message, unsigned char mlen) {
    unsigned long reg = 0;

    std::cout << "==== Primera Parte: Inserción de bits ====" << std::endl;
    for (unsigned int i = mlen; i > 0; i--) {
        unsigned long before = reg;
        unsigned int bit = (message >> (i - 1)) & 0x01;
        reg = (reg << 1) | bit;
        bool xor_applied = false;
        if (reg & (1 << PLEN)) {
            reg ^= POLY;
            xor_applied = true;
        }
        std::cout << "i=" << i
                  << " | bit=" << bit
                  << " | reg antes = " << std::bitset<26>(before)
                  << " | reg después = " << std::bitset<26>(reg)
                  << (xor_applied ? "  <-- XOR aplicado" : "")
                  << std::endl;
    }

    std::cout << "\n==== Segunda Parte: Desplazamientos finales ====" << std::endl;
    for (unsigned int i = PLEN; i > 0; i--) {
        unsigned long before = reg;
        reg <<= 1;
        bool xor_applied = false;
        if (reg & (1 << PLEN)) {
            reg ^= POLY;
            xor_applied = true;
        }
        std::cout << "Desplazamiento " << (PLEN - i + 1)
                  << " | reg antes = " << std::bitset<26>(before)
                  << " | reg después = " << std::bitset<26>(reg)
                  << (xor_applied ? "  <-- XOR aplicado" : "")
                  << std::endl;
    }

    unsigned int result = reg & ((1 << PLEN) - 1);
    std::cout << "\n==== Resultado final ====" << std::endl;
    std::cout << "S(x) = " << std::bitset<10>(result) << " (decimal: " << result << ")" << std::endl;

    return result;
}

int main() {
    unsigned long message = 0x1230;
    unsigned char mlen = 16;

    std::cout << "Mensaje = 0x" << std::hex << message
              << " = " << std::bitset<16>(message) << std::dec << std::endl;

    unsigned int syndrome = calc_syndrome(message, mlen);
    return 0;
}
