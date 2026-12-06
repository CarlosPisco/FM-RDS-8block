#include <iostream>
#include <bitset>

const unsigned long POLY = 0x5B9;
const unsigned char PLEN = 10;

unsigned int calc_syndrome(unsigned long message, unsigned char mlen) {
    unsigned long reg = 0;
    for (unsigned int i = mlen; i > 0; i--) {
        reg = (reg << 1) | ((message >> (i-1)) & 0x01);
        if (reg & (1 << PLEN)) reg ^= POLY;
    }
    for (unsigned int i = PLEN; i > 0; i--) {
        reg <<= 1;
        if (reg & (1 << PLEN)) reg ^= POLY;
    }
    return reg & ((1 << PLEN) - 1);
}

int main() {
    unsigned int input16;
    unsigned int offset;
    
    std::cout << "Ingrese un número de 16 bits (0-65535): ";
    std::cin >> input16;
    
    unsigned int syndrome = calc_syndrome(input16, 16);
    unsigned long block26 = (static_cast<unsigned long>(input16) << 10) | syndrome;
    
    std::cout << "Número original en binario (16 bits): " << std::bitset<16>(input16) << std::endl;
    std::cout << "Síndrome en binario (10 bits): " << std::bitset<10>(syndrome) << std::endl;
    std::cout << "Número combinado (26 bits): " << std::bitset<26>(block26) << std::endl;
    
    std::cout << "Ingrese un número de 26 bits para XOR (0-67108863): ";
    std::cin >> offset;
    
    unsigned long xor_result = block26 ^ offset;
    
    std::cout << "Número XOR (26 bits): " << std::bitset<26>(xor_result) << std::endl;
    std::cout << "Número XOR en decimal: " << xor_result << std::endl;
    
    unsigned int final_syndrome = calc_syndrome(xor_result, 26);
    
    std::cout << "Síndrome final en binario (10 bits): " << std::bitset<10>(final_syndrome) << std::endl;
    std::cout << "Síndrome final en decimal: " << final_syndrome << std::endl;
    
    return 0;
}

