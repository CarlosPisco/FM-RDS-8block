/*
 * Copyright (C) 2014, 2016 Bastian Bloessl <bloessl@ccs-labs.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/> .
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "encoder_impl.h"
#include "constants.h"
#include <gnuradio/io_signature.h>
#include <boost/spirit/include/qi.hpp>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include <cstdio>
#include <iostream>  // Necesario para std::cout
#include <iomanip> 

#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <sstream>


using namespace gr::rds;

#define NUM_BLOCKS 8
#define BITS_PER_GROUP (NUM_BLOCKS * 26)
#define BYTES_PER_GROUP (NUM_BLOCKS * 26 / 8)
#define BYTES_IMAGES_PER_GROUP 14

unsigned int extension_code;

/*/added


std::ifstream file("/home/carlos/Descargas/hola.txt", std::ios::binary);
std::vector<unsigned char> file_data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

*/


unsigned int get_extension_code(const std::string& ext) {
    if (ext == "txt") return 0;
    if (ext == "png") return 1;
    if (ext == "jpg") return 2;
    if (ext == "pdf") return 3;
    if (ext == "bin") return 4;
    if (ext == "mp3") return 5;
    if (ext == "wav") return 6;
    if (ext == "html") return 7;
	if (ext == "mp4") return 8;
    return 15;  // default: unknown 
}


encoder_impl::encoder_impl (unsigned char pty_locale, int pty, bool ms,
		std::string ps, double af1, bool tp,
		bool ta, int pi_country_code, int pi_coverage_area,
		int pi_reference_number, std::string radiotext,const std::string& filepath)
	: gr::sync_block ("gr_rds_encoder",
			gr::io_signature::make (0, 0, 0),
			gr::io_signature::make (1, 1, sizeof(unsigned char))),
	pty_locale(pty_locale),
	d_filepath(filepath) {

	message_port_register_in(pmt::mp("rds in"));
	set_msg_handler(pmt::mp("rds in"), [this](pmt::pmt_t msg) { this->rds_in(msg); });

	std::memset(infoword,    0, sizeof(infoword));
	std::memset(checkword,   0, sizeof(checkword));
	std::memset(groups,      0, sizeof(groups));

	nbuffers             = 0;
	d_g0_counter         = 0;
	d_g2_counter         = 0;
	d_g3_counter         = 0;
	d_g_file_counter    = 0; //added
	header_sent			= false; //added
	d_current_buffer     = 0;
	d_buffer_bit_counter = 0;

	PI                   = (pi_country_code & 0xF) << 12 |
	                       (pi_coverage_area & 0xF) << 8 |
	                       (pi_reference_number);
	PTY                  = pty;     // programm type (education)
	TP                   = tp;      // traffic programm
	TA                   = ta;      // traffic announcement
	MS                   = ms;      // music/speech switch (1=music)
	AF1                  = af1;     // alternate frequency 1

	DP                   = 3;
	extent               = 2;
	event                = 1340;
	location             = 11023;

	//set_radiotext(std::string(radiotext));
	//set_ps(ps);

	//std::string filepath = "/home/carlos/Documentos/archivos/music.png"; 

	std::ifstream file(d_filepath, std::ios::binary);
    if (!file) {
        std::cerr << "Error: No se pudo abrir el archivo." << std::endl;
    } else {
        file_data = std::vector<unsigned char>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::cout << "Archivo cargado, tamaño: " << file_data.size() << " bytes" << std::endl;
    }

	std::string extension;
	

	size_t dot_pos = d_filepath.find_last_of(".");
	if (dot_pos != std::string::npos) {
		extension = d_filepath.substr(dot_pos + 1);  // obtiene "png" por ejemplo
		std::cout << "Extensión detectada: " << extension << std::endl;
		extension_code = get_extension_code(extension);  // <-- guardar en variable miembro
	} else {
		extension_code = 15;  // default
	}


	size_t slash = d_filepath.find_last_of("/\\");
	std::string full_name = (slash == std::string::npos)
							? d_filepath
							: d_filepath.substr(slash + 1);

	// Separar nombre y extensión real
	size_t dot = full_name.find_last_of(".");
	if (dot != std::string::npos) {
		file_name = full_name.substr(0, dot);   // "audioCut"
	} else {
		file_name = full_name;                  // por si no tiene extensión
	}

	std::cout << "Nombre del archivo detectado: \"" << file_name << "\" (sin extensión)" << std::endl;

	// Limitar file_name a 8 caracteres (máximo permitido por tus infowords)
	if (file_name.size() > 8) {
		std::cout << "Nombre demasiado largo, será truncado a: ";
		file_name = file_name.substr(0, 8);
		std::cout << "\"" << file_name << "\"" << std::endl;
	}
	

	// which groups are set
	//groups[ 0] = 1; // basic tuning and switching
	//groups[ 1] = 1; // Extended Country Code
	//groups[ 2] = 1; // radio text.
	//groups[ 3] = 1; // announce TMC
	//groups[ 4] = 1; // clock time
	//groups[ 8] = 1; // tmc
	//groups[11] = 1;
	groups[12] = 1; //added

	rebuild();
}

encoder_impl::~encoder_impl() {
	free(buffer);
}

size_t encoder_impl::calculate_required_buffers(size_t file_size, size_t chunk_size) {
    size_t chunks = (file_size + chunk_size - 1) / chunk_size;  // ceil division
    size_t extra_headers = chunks / 256;  // cada 256 envíos, reenviamos CFFF
    return chunks + extra_headers;
}



void encoder_impl::rebuild() { //revisar tamaño chunck_size

	std::cout << "Tamaño de file_data:  " << file_data.size() << " bytes" << std::endl; //added

	std::cout << "Tamaño de file_data / 14: " << (file_data.size() / BYTES_IMAGES_PER_GROUP) +1<<  std::endl; //added chunk_size

	gr::thread::scoped_lock lock(d_mutex);//ga

	count_groups();
	//std::cout << "nbuffers: " << nbuffers << std::endl;
	d_current_buffer = 0;

	// allocate memory for nbuffers buffers of 104 unsigned chars each
	buffer = (unsigned char **)malloc(nbuffers * sizeof(unsigned char *));
	for(int i = 0; i < nbuffers; i++) {
		buffer[i] = (unsigned char *)malloc(BITS_PER_GROUP * sizeof(unsigned char));
		for(int j = 0; j < BITS_PER_GROUP; j++) buffer[i][j] = 0;
	}
	

	size_t total_required_groups = calculate_required_buffers(file_data.size(), BYTES_IMAGES_PER_GROUP);

	// prepare each of the groups
	for(int i = 0; i < 32; i++) {
		if(groups[i] == 1) {
			create_group(i % 16, (i < 16) ? false : true);
			if(i % 16 == 0)  // if group is type 0, call 3 more times
				for(int j = 0; j < 3; j++) create_group(i % 16, (i < 16) ? false : true);
			if(i % 16 == 2) // if group type is 2, call 15 more times
				for(int j = 0; j < 15; j++) create_group(i % 16, (i < 16) ? false : true);
			if(i % 16 == 3)  // if group is type 3, call 1 more times
				create_group(i % 16, (i < 16) ? false : true);
			//	for (int j = 0; j < 30; j++) create_group(i % 16, false);//added
			if(i % 16 == 12) {  
				for (size_t j = 0; j < total_required_groups; j++){ //chunk_size
					create_group(i % 16, (i < 16) ? false : true);
				}

			}


		}
	}

	d_current_buffer = 0;
	std::cout << "nbuffers: " << nbuffers << std::endl;
}

void encoder_impl::rds_in(pmt::pmt_t msg) {
	if(!pmt::is_pair(msg)) {
		return;
	}

	using std::cout;
	using std::endl;
	using boost::spirit::qi::phrase_parse;
	using boost::spirit::qi::lexeme;
	using boost::spirit::qi::char_;
	using boost::spirit::qi::hex;
	using boost::spirit::qi::int_;
	using boost::spirit::qi::uint_;
	using boost::spirit::qi::bool_;
	using boost::spirit::qi::double_;
	using boost::spirit::qi::space;
	using boost::spirit::qi::blank;
	using boost::spirit::qi::lit;

	int msg_len = pmt::blob_length(pmt::cdr(msg));
	std::string in = std::string((char*)pmt::blob_data(pmt::cdr(msg)), msg_len);
	cout << "input string: " << in << "   length: " << in.size() << endl;

	unsigned int ui1;
	std::string s1;
	bool b1;
	double d1;

	// state
	if(phrase_parse(in.begin(), in.end(),
			"status", space)) {
		cout << "print state" << endl;
		//print_state();

	// pty
	} else if(phrase_parse(in.begin(), in.end(),
			"pty" >> (("0x" >> hex) | uint_), space, ui1)) {
		cout << "set pty: " << ui1 << endl;
		set_pty(ui1);

	// radio text
	} else if(phrase_parse(in.begin(), in.end(),
			"text" >> lexeme[+(char_ - '\n')] >> -lit("\n"),
			space, s1)) {
		cout << "text: " << s1 << endl;
		set_radiotext(s1);

	// ps
	} else if(phrase_parse(in.begin(), in.end(),
			"ps" >> lexeme[+(char_ - '\n')] >> -lit("\n"),
			space, s1)) {
		cout << "ps: " << s1 << endl;
		set_ps(s1);

	// ta
	} else if(phrase_parse(in.begin(), in.end(),
			"ta" >> bool_,
			space, b1)) {
		cout << "ta: " << b1 << endl;
		set_ta(b1);

	// tp
	} else if(phrase_parse(in.begin(), in.end(),
			"tp" >> bool_,
			space, b1)) {
		cout << "tp: " << b1 << endl;
		set_tp(b1);

	// MS
	} else if(phrase_parse(in.begin(), in.end(),
			"ms" >> bool_,
			space, b1)) {
		cout << "ms: " << b1 << endl;
		set_ms(b1);

	// PI
	} else if(phrase_parse(in.begin(), in.end(),
			"pi" >> lit("0x") >> hex, space, ui1)) {
		cout << "set pi: " << ui1 << endl;
		set_pi(ui1);

	// AF1
	} else if(phrase_parse(in.begin(), in.end(),
			"af1" >> double_, space, d1)) {
		cout << "set af1: " << d1 << endl;
		set_af1(d1);

	// no match / unkonwn command
	} else {
		cout << "not understood" << endl;
	}

	rebuild();
}

// music/speech
void encoder_impl::set_ms(bool ms) {
	MS = ms;
	std::cout << "setting Music/Speech code to " << ms << " (";
	if(ms) std::cout << "music)" << std::endl;
	else std::cout << "speech)" << std::endl;
}

// alternate frequency
void encoder_impl::set_af1(double af1) {
	AF1 = af1;
}

// traffic program indication
void encoder_impl::set_tp(bool tp) {
	TP = tp;
}

// traffic announcment
void encoder_impl::set_ta(bool ta) {
	TA = ta;
}

// program type
void encoder_impl::set_pty(unsigned int pty) {
	if(pty > 31) {
		std::cout << "warning: ignoring invalid pty: " << std::endl;
	} else {
		PTY = pty;
		std::cout << "setting pty to " << pty << " (" << pty_table[pty][pty_locale] << ")" << std::endl;
	}
}

// program identification
void encoder_impl::set_pi(unsigned int pi) {
	if(pi > 0xFFFF) {
		std::cout << "warning: ignoring invalid pi: " << std::endl;
	} else {
		PI = pi;
		std::cout << "setting pi to " << std::hex << pi << std::endl;
		if(pi & 0xF000)
			std::cout << "    country code " << pi_country_codes[((pi & 0xF000) >> 12) - 1][0] << std::endl;
		else
			std::cout << "    country code 0 (incorrect)" << std::endl;
		std::cout << "    coverage area " << coverage_area_codes[(pi & 0xF00) >> 8] << std::endl;
		std::cout << "    program reference number " << (pi & 0xFF) << std::dec << std::endl;
	}
}

// radiotext
void encoder_impl::set_radiotext(std::string text) {
		size_t len = std::min(sizeof(radiotext), text.length());

		std::memset(radiotext, ' ', sizeof(radiotext));
		std::memcpy(radiotext, text.c_str(), len);

		//comment 
		std::cout << "ENCODER Nuevo Radiotext recibido: " << text << std::endl;
}

// program service name
void encoder_impl::set_ps(std::string ps) {
		size_t len = std::min(sizeof(PS), ps.length());

		std::memset(PS, ' ', sizeof(PS));
		std::memcpy(PS, ps.c_str(), len);

		std::cout << "PS set to \"" << ps << "\"" << std::endl;
		rebuild();
}


/* see Annex B, page 64 of the standard */
unsigned int encoder_impl::calc_syndrome(unsigned long message,
		unsigned char mlen) {

	unsigned long reg = 0;
	unsigned int i;
	const unsigned long poly = 0x5B9;
	const unsigned char plen = 10;

	for (i = mlen; i > 0; i--)  {
		reg = (reg << 1) | ((message >> (i - 1)) & 0x01);
		if (reg & (1 << plen)) reg = reg ^ poly;
	}
	for (i = plen; i > 0; i--) {
		reg = reg << 1;
		if (reg & (1 << plen)) reg = reg ^ poly;
	}
	return reg & ((1 << plen) - 1);
}

/* see page 41 in the standard; this is an implementation of AF method A
 * FIXME need to add code that declares the number of AF to follow... */
unsigned int encoder_impl::encode_af(const double af) {
	std::cout << "encoding " << af << std::endl;
	unsigned int af_code = 0;
	if(( af >= 87.6) && (af <= 107.9))
		af_code = nearbyint((af - 87.5) * 10);
	else if((af >= 153) && (af <= 279))
		af_code = nearbyint((af - 144) / 9);
	else if((af >= 531) && (af <= 1602))
		af_code = nearbyint((af - 531) / 9 + 16);
	else
		printf("invalid alternate frequency: %f\n", af);
	return af_code;
}

/* count and print present groups */
void encoder_impl::count_groups(void) { //revisar tamaño chunck_size
	int ngroups = 0;
	nbuffers = 0;
	size_t file_size = file_data.size();
	//printf("groups present: ");
	for(int i = 0; i < 32; i++) {
		if(groups[i] == 1) {
			ngroups++;
			//printf("%i%c ", i % 16, (i < 16) ? 'A' : 'B');
			if(i % 16 == 0)  // group 0
				nbuffers += 4;
			else if(i % 16 == 2)  // group 2
				nbuffers += 16;
			else if(i % 16 == 3)
				nbuffers += 2;
			else if (i % 16 == 12){   //added
    			//nbuffers += (file_data.size() / 4) + 1;  // added Calcula el número de buffers necesarios
				//size_t file_size = file_data.size();
				if (file_size / BYTES_IMAGES_PER_GROUP > static_cast<size_t>(std::numeric_limits<int>::max())) { //chunk_size
					std::cerr << "Error: El tamaño del archivo es demasiado grande para ser manejado." << std::endl;
					return;
				}
				nbuffers += static_cast<int>(calculate_required_buffers(file_size, BYTES_IMAGES_PER_GROUP))+1;
			}
			else
				nbuffers++;
			
		}
	}

	printf("(%i groups)\n", ngroups);
}

/* create the 4 infowords, according to group type.
 * then calculate checkwords and put everything in the groups */
void encoder_impl::create_group(const int group_type, const bool AB) {

	infoword[0] = PI;
	infoword[1] = (((group_type & 0xf) << 12) | (AB << 11) | (TP << 10) | (PTY << 5));

	if(group_type == 0) prepare_group0(AB); // Basic Tuning and Switching Information
	else if(group_type == 1) prepare_group1a(); // Program Item Number and Slow Labeling Codes
	else if(group_type == 2) prepare_group2(AB); // Radiotext
	else if(group_type == 3) prepare_group3a(); // Applications Identification for ODA
	else if(group_type == 4) prepare_group4a(); // Clock-Time and Date
	else if(group_type == 8) prepare_group8a(); // Traffic Message Channel (TMC)
	else if(group_type == 11) prepare_group11a(); 
	else if(group_type == 12) prepare_group_file(); //added
	else printf("preparation of group %i not yet supported\n", group_type);
	//printf("data: %04X %04X %04X %04X, ", infoword[0], infoword[1], infoword[2], infoword[3]);

	for(int i= 0; i < NUM_BLOCKS; i++) {
		checkword[i]=calc_syndrome(infoword[i], 16);
		block[i] = ((infoword[i] & 0xffff) << 10) | (checkword[i] & 0x3ff);
		// add the offset word
		if((i == 2) && AB) block[2] ^= offset_word[8]; //cambio pasando el C' al final
		else block[i] ^= offset_word[i];
	}
	//printf("group: %04X %04X %04X %04X\n", block[0], block[1], block[2], block[3]);

	prepare_buffer(d_current_buffer);
	d_current_buffer++;
}

void encoder_impl::prepare_group0(const bool AB) {
	std::cout << "preparingg 0" << std::endl;
	infoword[1] = infoword[1] | (TA << 4) | (MS << 3);
	//FIXME: make DI configurable
	if(d_g0_counter == 3)
		infoword[1] = infoword[1] | 0x5;  // d0=1 (stereo), d1-3=0
	infoword[1] = infoword[1] | (d_g0_counter & 0x3);
	if(!AB) {
		infoword[2] = (225 << 8) | // 1 AF follows
			(encode_af(AF1/1000000) & 0xff);
	} else {
		infoword[2] = PI;
	}
	infoword[3] = (PS[2 * d_g0_counter] << 8) | PS[2 * d_g0_counter + 1];
	d_g0_counter++;
	if(d_g0_counter > 3) d_g0_counter = 0;
}

void encoder_impl::prepare_group2(const bool AB) {
	//std::cout << "preparing group 2" << std::endl;
	infoword[1] = infoword[1] | ((AB << 4) | (d_g2_counter & 0xf));
	if(!AB) {
		infoword[2] = (radiotext[d_g2_counter * 4] << 8 | radiotext[d_g2_counter * 4 + 1]);
		infoword[3] = (radiotext[d_g2_counter * 4 + 2] << 8 | radiotext[d_g2_counter * 4 + 3]);
	}
	else {
		infoword[2] = PI;
		infoword[3] = (radiotext[d_g2_counter * 2] << 8 | radiotext[d_g2_counter * 2 + 1]);
	}
	
	//std::cout << "Valor de d_g2_counter: " << d_g2_counter << std::endl;

	d_g2_counter++;
	d_g2_counter %= 16;
}
	
void encoder_impl::prepare_group1a(void) {
	std::cout << "preparing group 1" << std::endl;
	//infoword[1] = infoword[1] | (1 << 4); // TMC in 8A
	infoword[2] = (0x80 << 8) | 0xE0;
	infoword[3] = 0; // time
}

void encoder_impl::prepare_group3a(void) {
	std::cout << "preparing group 3" << std::endl;
	if(d_g3_counter) {
		infoword[1] = infoword[1] | (0x31d0 & 0x1f);
		infoword[2] = 0x6280;
		infoword[3] = 0xcd46;
	} else {
		infoword[1] = infoword[1] | (0x31d0 & 0x1f);
		infoword[2] = 0x0066;
		infoword[3] = 0xcd46; // AID for TMC (Alert C)
	}
	d_g3_counter++;
	d_g3_counter %= 2;
}

/* see page 28 and Annex G, page 81 in the standard */
/* FIXME this is supposed to be transmitted only once per minute, when
 * the minute changes */
void encoder_impl::prepare_group4a(void) {
	time_t rightnow;
	tm *utc;

	time(&rightnow);
	//printf("%s", asctime(localtime(&rightnow)));

	/* we're supposed to send UTC time; the receiver should then add the
	* local timezone offset */
	utc = gmtime(&rightnow);
	int m = utc->tm_min;
	int h = utc->tm_hour;
	int D = utc->tm_mday;
	int M = utc->tm_mon + 1;  // January: M=0
	int Y = utc->tm_year;
	int toffset=localtime(&rightnow)->tm_hour-h;

	int L = ((M == 1) || (M == 2)) ? 1 : 0;
	int mjd=14956+D+int((Y-L)*365.25)+int((M+1+L*12)*30.6001);

	infoword[1]=infoword[1]|((mjd>>15)&0x3);
	infoword[2]=(((mjd>>7)&0xff)<<8)|((mjd&0x7f)<<1)|((h>>4)&0x1);
	infoword[3]=((h&0xf)<<12)|(((m>>2)&0xf)<<8)|((m&0x3)<<6)|
		((toffset>0?0:1)<<5)|((abs(toffset*2))&0x1f);
}

// TMC Alert-C
void encoder_impl::prepare_group8a(void) {
	infoword[1] = infoword[1] | (1 << 3) | (DP & 0x7);
	infoword[2] = (1 << 15) | ((extent & 0x7) << 11) | (event & 0x7ff);
	infoword[3] = location;
}

// for now single-group only
void encoder_impl::prepare_group11a(void) {
	std::cout << "preparing group 11" << std::endl;
	infoword[1] = infoword[1] | (0xb1c8 & 0x1f);
	infoword[2] = 0x2038;
	infoword[3] = 0x4456;
}

//added
void encoder_impl::prepare_group_file() {
	//std::cout << "preparing group 12" << std::endl;
    //static bool header_sent = false;  // Indicador para saber si ya enviamos el tamaño de la imagen
	static size_t last_high_position = 0; 

	static bool log_inicio_mostrado = false;
    static bool log_fin_mostrado = false;

    size_t chunk_size = BYTES_IMAGES_PER_GROUP;  
    size_t total_file_size = file_data.size();

	// Variables para timestamps
	static std::chrono::steady_clock::time_point tiempo_inicio;
    static auto hora_inicio_real = std::chrono::system_clock::now();
	static int transmision_numero = 0;

	bool cambió_parte_alta = ((d_g_file_counter >> 8) != last_high_position);

	
    if (!header_sent || (cambió_parte_alta)) {
        
		if (!log_inicio_mostrado) {
            transmision_numero++;
            tiempo_inicio = std::chrono::steady_clock::now();
            hora_inicio_real = std::chrono::system_clock::now();

            
            // Formatear timestamp
            auto now_c = std::chrono::system_clock::to_time_t(hora_inicio_real);
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                hora_inicio_real.time_since_epoch()) % 1000;
            
            std::cout << "\n╔════════════════════════════════════════════════════════╗" << std::endl;
            std::cout << "║  TRANSMISIÓN #" << std::setw(3) << transmision_numero 
                      << " - INICIO                              ║" << std::endl;
            std::cout << "╠════════════════════════════════════════════════════════╣" << std::endl;
            std::cout << "║  Timestamp:  " 
                      << std::put_time(std::localtime(&now_c), "%Y-%m-%d %H:%M:%S")
                      << "." << std::setfill('0') << std::setw(3) << ms.count()
                      << std::setfill(' ') << "          ║" << std::endl;
            std::cout << "║  Tamaño:     " << std::setw(10) << total_file_size 
                      << " bytes                         ║" << std::endl;
            std::cout << "║  Fragmentos: " << std::setw(10) 
                      << ((total_file_size + chunk_size - 1) / chunk_size)
                      << " grupos                        ║" << std::endl;
            std::cout << "║  Extensión:  " << std::setw(10);
            switch(extension_code) {
                case 0: std::cout << ".txt"; break;
                case 1: std::cout << ".png"; break;
                case 2: std::cout << ".jpg"; break;
                case 3: std::cout << ".pdf"; break;
                case 4: std::cout << ".bin"; break;
                case 5: std::cout << ".mp3"; break;
                case 6: std::cout << ".wav"; break;
                case 7: std::cout << ".html"; break;
                case 8: std::cout << ".mp4"; break;
                default: std::cout << ".dat"; break;
            }
            std::cout << "                                  ║" << std::endl;
            std::cout << "╚════════════════════════════════════════════════════════╝\n" << std::endl;


            
            log_inicio_mostrado = true;
        }

        //infoword[0] = PI;
        infoword[0] = 0xFFFF;  // Tipo de grupo personalizado
		infoword[1] = 0xC000 | ((extension_code & 0xF) << 8);  // 4 bits para la extensión
        infoword[2] = (total_file_size >> 16) & 0xFFFF;  // Los primeros 2 bytes del tamaño
        infoword[3] = total_file_size & 0xFFFF;  // Los últimos 2 bytes del tamaño

		std::string fname = file_name;   // deberías guardar el nombre al cargar el archivo
		if (fname.size() > 8)
			fname = fname.substr(0, 8);  // limitar a 8 caracteres

		unsigned char fname_bytes[8] = {0};
		std::memcpy(fname_bytes, fname.c_str(), fname.size());

		infoword[4] = (fname_bytes[0] << 8) | fname_bytes[1];
		infoword[5] = (fname_bytes[2] << 8) | fname_bytes[3];
		infoword[6] = (fname_bytes[4] << 8) | fname_bytes[5];
		infoword[7] = (fname_bytes[6] << 8) | fname_bytes[7];


        header_sent = true;
        

		last_high_position = (d_g_file_counter >> 8);

        return;
    }

	//Datos

    size_t file_offset = d_g_file_counter * chunk_size;

	unsigned int index = d_g_file_counter & 0xFFFF; // 16 bits

    infoword[0] = index;

    for (int i = 1; i <= NUM_BLOCKS-1; ++i) {
    	infoword[i] = 0;
	}


	//se adecuan los 7 bloques para cada envio, los 7 bytes correspondientes al index
	// que se encuentra avanzando

	for (int i = 0; i < 14; ++i) {
		if (file_offset + i < total_file_size) {
			int idx = 1 + (i / 2); // 0-1 → 1, 2-3 → 2, 4-5 → 3
			int shift = (i % 2 == 0) ? 8 : 0; 
			infoword[idx] |= (file_data[file_offset + i] << shift);
		}
	}
	

	
	std::cout<< "Encoder grupo generado: ";
	for (int i = 0; i <= NUM_BLOCKS-1; ++i) {
		std::cout << std::hex << std::setfill('0') << std::setw(4) << infoword[i] << " ";
	}

    std::cout << std::dec << std::endl; // Restaurar impresión decimal
	

	// Log solo al final (último fragmento)
    if (!log_fin_mostrado && (file_offset + chunk_size >= total_file_size)) {
        auto tiempo_fin = std::chrono::steady_clock::now();
        auto hora_fin_real = std::chrono::system_clock::now();
        
        // Calcular duración
        auto duracion = std::chrono::duration_cast<std::chrono::milliseconds>(
            tiempo_fin - tiempo_inicio);
        
        
        // Formatear timestamp de fin
        auto now_c = std::chrono::system_clock::to_time_t(hora_fin_real);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            hora_fin_real.time_since_epoch()) % 1000;
        
        std::cout << "\n╔════════════════════════════════════════════════════════╗" << std::endl;
        std::cout << "║  TRANSMISIÓN #" << std::setw(3) << transmision_numero 
                  << " - FIN                                 ║" << std::endl;
        std::cout << "╠════════════════════════════════════════════════════════╣" << std::endl;
        std::cout << "║  Timestamp:  " 
                  << std::put_time(std::localtime(&now_c), "%Y-%m-%d %H:%M:%S")
                  << "." << std::setfill('0') << std::setw(3) << ms.count()
                  << std::setfill(' ') << "          ║" << std::endl;
        std::cout << "║  Buffers:    " << std::setw(10) << nbuffers 
                  << " grupos                        ║" << std::endl;
        std::cout << "╚════════════════════════════════════════════════════════╝\n" << std::endl;
        
        log_fin_mostrado = true;
        
        //Resetear flags para la siguiente transmisión
        log_inicio_mostrado = false;
        log_fin_mostrado = false;
    }

    d_g_file_counter++;  // Incrementar el contador para el siguiente fragmento
}

//added

void encoder_impl::prepare_buffer(int which) {
	int q=0, i=0, j=0, a=0, b=0;
	unsigned char temp[BYTES_PER_GROUP]; // 13*8=104
	std::memset(temp, 0, BYTES_PER_GROUP);

	for(q = 0; q < BITS_PER_GROUP; q++) {
		a = floor(q / 26);
		b = 25 - q % 26;
		buffer[which][q] = (unsigned char)(block[a] >> b) & 0x1;
		i = floor(q / 8);
		j = 7 - q % 8;
		temp[i] = temp[i]|(buffer[which][q] << j);
	}
	//printf("buffer[%i]: ", which);
	//for(i = 0; i < 13; i++) printf("%02X", temp[i]);
	//printf("\n")


}

//////////////////////// WORK ////////////////////////////////////
int encoder_impl::work (int noutput_items,
		gr_vector_const_void_star &input_items,
		gr_vector_void_star &output_items) {

	gr::thread::scoped_lock lock(d_mutex);
	unsigned char *out = (unsigned char *) output_items[0];

	// Variables estáticas para tracking de transmisiones
    static int tx_count = 0;
    static bool en_transmision = false;
    static std::chrono::steady_clock::time_point tiempo_inicio;
    static std::chrono::system_clock::time_point hora_inicio_real;

	for(int i = 0; i < noutput_items; i++) {
		// Detectar inicio de transmisión (buffer 0, bit 0)
        if (d_current_buffer == 0 && d_buffer_bit_counter == 0 && !en_transmision) {
            tx_count++;
            tiempo_inicio = std::chrono::steady_clock::now();
            hora_inicio_real = std::chrono::system_clock::now();
            
            // Formatear timestamp con milisegundos
            auto now_c = std::chrono::system_clock::to_time_t(hora_inicio_real);
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                hora_inicio_real.time_since_epoch()) % 1000;
            
            std::cout << "\n╔════════════════════════════════════════════════════════╗" << std::endl;
            std::cout << "║  TRANSMISIÓN #" << std::setw(3) << tx_count 
                      << " - INICIO                              ║" << std::endl;
            std::cout << "╠════════════════════════════════════════════════════════╣" << std::endl;
            std::cout << "║  Timestamp:  " 
                      << std::put_time(std::localtime(&now_c), "%Y-%m-%d %H:%M:%S")
                      << "." << std::setfill('0') << std::setw(3) << ms.count()
                      << std::setfill(' ') << "          ║" << std::endl;
            std::cout << "║  Tamaño:     " << std::setw(10) << file_data.size() 
                      << " bytes                         ║" << std::endl;
            std::cout << "║  Buffers:    " << std::setw(10) << nbuffers 
                      << " grupos                        ║" << std::endl;
            std::cout << "╚════════════════════════════════════════════════════════╝" << std::endl;
            
            en_transmision = true;


			if (tx_count >= 20 && tx_count % 10 == 0) {
				std::cout << " Enviando TX_IN_PROGRESS al TX_MANAGER (transmisión #" 
					<< tx_count << ")" << std::endl;
				
				// Crear socket UDP
				int sock = socket(AF_INET, SOCK_DGRAM, 0);
				if (sock >= 0) {
					struct sockaddr_in dest_addr;
					memset(&dest_addr, 0, sizeof(dest_addr));
					dest_addr.sin_family = AF_INET;
					dest_addr.sin_port = htons(47002);
					dest_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
					
					// Construir JSON con transmision_numero VARIABLE (no hardcoded)
					char time_buf[64];
					strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%S", localtime(&now_c));
					
					std::ostringstream json;
					json << "{"
						<< "\"event\":\"tx_in_progress\","
						<< "\"timestamp\":\"" << time_buf << "\","
						<< "\"tx_count\":" << tx_count << ","  
						<< "\"file_size\":" << file_data.size() << ","
						<< "\"filename\":\"" << d_filepath << "\""
						<< "}";
					
					std::string json_str = json.str();
					sendto(sock, json_str.c_str(), json_str.length(), 0,
						(struct sockaddr*)&dest_addr, sizeof(dest_addr));
					close(sock);
					
					std::cout << "   Enviado: " << json_str << std::endl;
				} else {
					std::cerr << "   ⚠️  Error creando socket UDP" << std::endl;
				}
			}


        }
        
        // Enviar datos
        out[i] = buffer[d_current_buffer][d_buffer_bit_counter];
        
        if(++d_buffer_bit_counter > BITS_PER_GROUP-1) {
            d_buffer_bit_counter = 0;
            int prev_buffer = d_current_buffer;
            d_current_buffer++;
            d_current_buffer = d_current_buffer % nbuffers;
            
            // Detectar fin de transmisión (vuelta al buffer 0)
            if (prev_buffer == nbuffers - 1 && d_current_buffer == 0 && en_transmision) {
                auto tiempo_fin = std::chrono::steady_clock::now();
                auto hora_fin_real = std::chrono::system_clock::now();
                
                // Calcular duración
                auto duracion = std::chrono::duration_cast<std::chrono::milliseconds>(
                    tiempo_fin - tiempo_inicio);
                
                
                // Formatear timestamp de fin
                auto now_c = std::chrono::system_clock::to_time_t(hora_fin_real);
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    hora_fin_real.time_since_epoch()) % 1000;
                
                std::cout << "\n╔════════════════════════════════════════════════════════╗" << std::endl;
                std::cout << "║  TRANSMISIÓN #" << std::setw(3) << tx_count 
                          << " - FIN                                 ║" << std::endl;
                std::cout << "╠════════════════════════════════════════════════════════╣" << std::endl;
                std::cout << "║  Timestamp:  " 
                          << std::put_time(std::localtime(&now_c), "%Y-%m-%d %H:%M:%S")
                          << "." << std::setfill('0') << std::setw(3) << ms.count()
                          << std::setfill(' ') << "          ║" << std::endl;
                std::cout << "╚════════════════════════════════════════════════════════╝\n" << std::endl;
                
                en_transmision = false;
            }
        }
	}

	

	return noutput_items;
}

encoder::sptr encoder::make (unsigned char pty_locale, int pty, bool ms,
		std::string ps, double af1, bool tp,
		bool ta, int pi_country_code, int pi_coverage_area,
		int pi_reference_number, std::string radiotext,
		const std::string& filepath) {

	return gnuradio::get_initial_sptr(
			new encoder_impl(pty_locale, pty, ms, ps, af1, tp, ta,
					pi_country_code, pi_coverage_area, pi_reference_number,
					radiotext, filepath));
}