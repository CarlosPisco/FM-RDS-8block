#include <iostream>
#include <fstream>
#include <vector>
#include <iomanip>

int main() {
    // Ruta del archivo PNG
    std::string input_path = "/home/carlos/Documentos/img/pucp.png";  // Cambia el nombre si es necesario
    std::string output_path = "image_bytes.txt";

    // Abrir imagen en modo binario
    std::ifstream input_file(input_path, std::ios::binary);
    if (!input_file) {
        std::cerr << "No se pudo abrir el archivo: " << input_path << std::endl;
        return 1;
    }

    // Leer todos los bytes en un vector
    std::vector<unsigned char> image_data((std::istreambuf_iterator<char>(input_file)),
                                          std::istreambuf_iterator<char>());

    // Mostrar tamaño
    std::cout << "Tamaño de la imagen: " << image_data.size() << " bytes." << std::endl;

    // Escribir los bytes en formato hexadecimal en un archivo .txt
    std::ofstream output_file(output_path);
    if (!output_file) {
        std::cerr << "No se pudo crear el archivo: " << output_path << std::endl;
        return 1;
    }

    for (size_t i = 0; i < image_data.size(); ++i) {
        output_file << std::hex << std::setw(2) << std::setfill('0') << (int)image_data[i] << " ";
        if ((i + 1) % 16 == 0) output_file << '\n';  // Opcional: salto de línea cada 16 bytes
    }

    std::cout << "Bytes exportados a: " << output_path << std::endl;

    return 0;
}
