/*
 * Copyright (C) 2014 Bastian Bloessl <bloessl@ccs-labs.org>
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

#define dout debug && std::cout
#define lout log && std::cout

#include "parser_impl.h"
#include "constants.h"
#include "tmc_events.h"
#include <gnuradio/io_signature.h>
#include <math.h>
#include <boost/locale.hpp>
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <limits>

#include <sstream>
#include <iomanip>
#include <algorithm>

#include <chrono>

#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstdio>  
#include <thread> 

#include <ctime>



using namespace gr::rds;

//added
static unsigned int first_block3_segment0 = 0;  // Almacena el bloque 3 del segmento 0, Si el contenido del bloque 3 es diferente, se detecta un nuevo mensaje en radiotext
static bool first_segment_received = false;
static size_t total_file_size = 0;
unsigned int total_size_hex=0;

using Clock = std::chrono::steady_clock;
static Clock::time_point tiempo_inicio;
static Clock::time_point tiempo_fin;
static bool tiempo_iniciado = false;


//tiempo de 10 envios

static std::vector<float> tiempos_recepcion;
static int transmisiones_completas = 0;
static bool completado = false;


//static const char* TX_ACK_IP   = "localhost"; // <-- IP del TX en tu LAN
//static const int   TX_ACK_PORT = 47000;          // <-- puerto UDP de escucha en TX
static const char* RX_POSTPROC = "./scriptRx.py"; // ruta al script
//static const int   RX_GUARD_MS = 800;            // “guard time” sugerido antes del próximo envío



//static unsigned int resume_index = 0xFFFFFFFE;
//added

parser::sptr
parser::make(bool log, bool debug, unsigned char pty_locale) {
	return gnuradio::get_initial_sptr(new parser_impl(log, debug, pty_locale));
}

parser_impl::parser_impl(bool log, bool debug, unsigned char pty_locale)
	: gr::block ("gr_rds_parser",
			gr::io_signature::make (0, 0, 0),
			gr::io_signature::make (0, 0, 0)),
	log(log),
	debug(debug),
	pty_locale(pty_locale),
	free_format{0, 0, 0, 0},
	no_groups(0),
	ps_on{' ',' ',' ',' ',' ',' ',' ',' '}
{
	message_port_register_in(pmt::mp("in"));
	set_msg_handler(pmt::mp("in"), [this](pmt::pmt_t msg) { this->parse(msg); });
	message_port_register_out(pmt::mp("out"));
	reset();
}

parser_impl::~parser_impl() {
}

void parser_impl::reset() {
	gr::thread::scoped_lock lock(d_mutex);

	radiotext_segment_flags            = 0;
	program_service_name_segment_flags = 0;
	af_pairs.clear();

	radiotext_AB_flag              = 0;
	traffic_program                = false;
	traffic_announcement           = false;
	music_speech                   = false;
	program_identification         = UINT_MAX;
	program_type                   = 0;
	pi_country_identification      = 0;
	pi_area_coverage               = 0;
	pi_program_reference_number    = 0;
	mono_stereo                    = false;
	artificial_head                = false;
	compressed                     = false;
	dynamic_pty                    = false;
}

/* type 0 = PI
 * type 1 = PS
 * type 2 = PTY
 * type 3 = flagstring: TP, TA, MuSp, MoSt, AH, CMP, stPTY
 * type 4 = RadioText
 * type 5 = ClockTime
 * type 6 = Alternative Frequencies */
void parser_impl::send_message(long msgtype, std::string msgtext) {
    std::string utf8text = boost::locale::conv::to_utf<char>(msgtext,"ISO-8859-2");
	pmt::pmt_t msg  = pmt::mp(utf8text);
	pmt::pmt_t type = pmt::from_long(msgtype);
	message_port_pub(pmt::mp("out"), pmt::make_tuple(type, msg));
}

/* BASIC TUNING: see page 21 of the standard */
void parser_impl::decode_type0(unsigned int *group, bool B) {

	//comentario
	/*std::cout << "DECODER Procesando Basic Tuning (PS, TP, TA, Music/Speech): "
          	<< std::hex << group[2] << " " << group[3] << std::endl;*/


	char flagstring[8]     = "0000000";

	traffic_program        = (group[1] >> 10) & 0x01;       // "TP"
	traffic_announcement   = (group[1] >>  4) & 0x01;       // "TA"
	music_speech           = (group[1] >>  3) & 0x01;       // "MuSp"

	bool decoder_control_bit      = (group[1] >> 2) & 0x01; // "DI"
	unsigned char segment_address =  group[1] & 0x03;       // "DI segment"

	char ps_1 = (group[3] >> 8) & 0xff;
	char ps_2 =  group[3]       & 0xff;

	if (program_service_name_segment_flags & (1 << segment_address)) {
		// Already received this segment. Check whether the characters have changed.
		if ((program_service_name[segment_address * 2] != ps_1) 
				|| (program_service_name[segment_address * 2 + 1] != ps_2)) {
			// The characters changed, so reset and start from scratch.
			program_service_name[segment_address * 2]     = ps_1;
			program_service_name[segment_address * 2 + 1] = ps_2;
			program_service_name_segment_flags = (1 << segment_address);
		}
	} else {
		// New segment received. Store it.
		program_service_name[segment_address * 2]     = ps_1;
		program_service_name[segment_address * 2 + 1] = ps_2;
		program_service_name_segment_flags |= (1 << segment_address);

		// If we now have all segments, report the full program service name.
		if (program_service_name_segment_flags == 0xf) {
			send_message(1, std::string(program_service_name, 8));
		}
	}

	/* see page 41, table 9 of the standard */
	switch (segment_address) {
		case 0:
			dynamic_pty=decoder_control_bit;
		break;
		case 1:
			compressed=decoder_control_bit;
		break;
		case 2:
			artificial_head=decoder_control_bit;
		break;
		case 3:
			mono_stereo=decoder_control_bit;
		break;
		default:
		break;
	}
	flagstring[0] = traffic_program        ? '1' : '0';
	flagstring[1] = traffic_announcement   ? '1' : '0';
	flagstring[2] = music_speech           ? '1' : '0';
	flagstring[3] = mono_stereo            ? '1' : '0';
	flagstring[4] = artificial_head        ? '1' : '0';
	flagstring[5] = compressed             ? '1' : '0';
	flagstring[6] = dynamic_pty            ? '1' : '0';

	if(!B) { // type 0A
		// Check whether this is a new pair of AF codes
		if (std::find(af_pairs.begin(), af_pairs.end(), group[2]) == af_pairs.end()) {
			af_pairs.push_back(group[2]);
			decode_af_pairs();
		}
	}

	lout << "==>" << std::string(program_service_name, 8)
		<< "<== -" << (traffic_program ? "TP" : "  ")
		<< '-' << (traffic_announcement ? "TA" : "  ")
		<< '-' << (music_speech ? "Music" : "Speech")
		<< '-' << (mono_stereo ? "STEREO" : "MONO")
		<< std::endl;

	send_message(3, flagstring);
}

void parser_impl::decode_af_pairs() {
	// Search for the first row, which indicates the number of frequencies
	int first_row = -1;
	int number_of_freqs = -1;
	int freqs_seen = 0;
	std::vector<int> freqs;

	for (unsigned int i = 0; i < af_pairs.size(); i++) {
		unsigned int af_1 = (af_pairs[i] >> 8);

		if ((af_1 >= 224) && (af_1 <= 249)) {
			first_row = i;
			number_of_freqs = af_1 - 224;
			break;
		}
	}

	if (number_of_freqs == 0) {
		return;
	}

	if (first_row >= 0) {
		unsigned int special_af = 0;
		for (unsigned int i = first_row; i < first_row + af_pairs.size(); i++) {
			unsigned int af_1 = (af_pairs[i % af_pairs.size()] >> 8);
			unsigned int af_2 = (af_pairs[i % af_pairs.size()] & 0xff);

			if ((int)i == first_row) {
				int freq = decode_af(af_2, false);
				if (freq >= 0) {
					freqs.push_back(freq);
					freqs_seen++;
					special_af = af_2;
				}
			} else if (af_1 == 250) {
				// One LF/MF frequency follows
				int freq = decode_af(af_2, true);
				if (freq >= 0) {
					freqs.push_back(freq);
					freqs_seen++;
				}
			} else {
				if ((af_1 == special_af) || (af_2 == special_af)) {
					// AF method B
					bool regional = (af_2 < af_1);

					unsigned int new_af = (af_1 == special_af) ? af_2 : af_1;
					int freq = decode_af(new_af, false);
					if (freq >= 0) {
						freqs.push_back(regional ? -freq : freq); // Negative indicates regional frequency
						freqs_seen += 2;
					}
				} else {
					int freq = decode_af(af_1, false);
					if (freq >= 0) {
						freqs.push_back(freq);
						freqs_seen++;
					}
					freq = decode_af(af_2, false);
					if (freq >= 0) {
						freqs.push_back(freq);
						freqs_seen++;
					}
				}
			}
		}

		// Check whether we have the whole frequency list
		if (freqs_seen == number_of_freqs) {
			std::stringstream af_stringstream;
			af_stringstream << std::fixed << std::setprecision(1);

			bool first = true;
			for (int freq : freqs) {
				bool regional = false;
				if (freq < 0) {
					freq = -freq;
					regional = true;
				}

				if (first) {
					first = false;
				} else {
					af_stringstream << ", ";
				}

				if (freq > 10000) {
					af_stringstream << (freq / 1000.0) << " MHz";
				} else {
					af_stringstream << freq << " kHz";
				}

				if (regional) {
					af_stringstream << " (regional)";
				}
			}

			send_message(6, af_stringstream.str());
			lout << "AF: " << af_stringstream.str() << std::endl;
		}
	}

}

int parser_impl::decode_af(unsigned int af_code, bool lf_mf) {
	if (lf_mf) {
		if ((af_code >= 1) && (af_code <= 15)) {
			return 153 + (af_code - 1) * 9; // LF (153-279kHz)
		} else if ((af_code >= 16) && (af_code < 135)) {
			return 531 + (af_code - 16) * 9; // MF (531-1602kHz)
		}
	} else {
		if ((af_code >= 1) && (af_code <= 204)) {
			return 87600 + (af_code - 1) * 100; // VHF (87.6-107.9MHz)
		}
	}

	return -1; // Invalid input
}

void parser_impl::decode_type1(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando PI y Slow Labelling Codes: "
          << std::hex << group[2] << " " << group[3] << std::endl;*/


	int ecc    = 0;
	int paging = 0;
	char country_code           = (group[0] >> 12) & 0x0f;
	char radio_paging_codes     =  group[1]        & 0x1f;
	int variant_code            = (group[2] >> 12) & 0x7;
	unsigned int slow_labelling =  group[2]        & 0xfff;
	int day    = (int)((group[3] >> 11) & 0x1f);
	int hour   = (int)((group[3] >>  6) & 0x1f);
	int minute = (int) (group[3]        & 0x3f);

	if(radio_paging_codes) {
		lout << "paging codes: " << int(radio_paging_codes) << " ";
	}
	if(day || hour || minute) {
		lout << "program item: " << day << ", " << hour << ", " << minute << " ";
	}

	if(!B){
		switch(variant_code){
			case 0: // paging + ecc
				paging = (slow_labelling >> 8) & 0x0f;
				ecc    =  slow_labelling       & 0xff;
				if(paging) {
					lout << "paging: " << paging << " ";
				}
				if((ecc > 223) && (ecc < 229)) {
					lout << "extended country code: "
						<< pi_country_codes[country_code-1][ecc-224]
						<< std::endl;
				} else {
					lout << "invalid extended country code: " << ecc << std::endl;
				}
				break;
			case 1: // TMC identification
				lout << "TMC identification code received" << std::endl;
				break;
			case 2: // Paging identification
				lout << "Paging identification code received" << std::endl;
				break;
			case 3: // language codes
				if(slow_labelling < 44) {
					lout << "language: " << language_codes[slow_labelling]
						<< std::endl;
				} else {
					lout << "language: invalid language code " << slow_labelling
						<< std::endl;
				}
				break;
			default:
				break;
		}
	}
}

void parser_impl::decode_type2(unsigned int *group, bool B){
	unsigned char text_segment_address_code = group[1] & 0x0f;
	//static unsigned char last_group_type = 0;

	//comentario
	std::cout << "DECODER Procesando RadioText (segmento "
			  << std::hex << int(text_segment_address_code) << "): "
			  << std::hex << group[2] << " " << group[3] << std::endl; 

	// when the A/B flag is toggled, flush your current radiotext
	// Cuando el bit A/B cambia (bit 4 del segundo bloque del grupo RDS),
	// significa que el mensaje de RadioText actual ha finalizado o ha cambiado.
	// Reiniciamos el buffer para evitar que se mezclen datos del mensaje anterior.
	if(radiotext_AB_flag != ((group[1] >> 4) & 0x01)) {
		radiotext_segment_flags = 0;
		std::cout << "Cambio detectado en el bit A/B. Reiniciando buffer de RadioText." << std::endl;//added
		//std::memset(radiotext, ' ', sizeof(radiotext));//added
	}
	radiotext_AB_flag = (group[1] >> 4) & 0x01; // Actualizamos el estado del bit A/B.

	//added
	// Detectar cambio en el contenido del primer segmento 0
    if (text_segment_address_code == 0) {
        if (!first_segment_received) {
            // Almacena el bloque 3 del primer segmento 0 recibido
            first_block3_segment0 = group[3];
            first_segment_received = true;
        } else if (group[3] != first_block3_segment0) {
            // Si el contenido del bloque 3 es diferente, se detecta un nuevo mensaje
            std::cout << "Cambio de data detectado en el bloque 3 del segmento 0. Reiniciando buffer de RadioText." << std::endl;
            std::memset(radiotext, ' ', sizeof(radiotext));
            radiotext_segment_flags = 0;
            first_block3_segment0 = group[3];  // Actualiza el valor almacenado
        }
    }

	//added

	if(!B) {
		radiotext[text_segment_address_code * 4    ] = (group[2] >> 8) & 0xff;
		radiotext[text_segment_address_code * 4 + 1] =  group[2]       & 0xff;
		radiotext[text_segment_address_code * 4 + 2] = (group[3] >> 8) & 0xff;
		radiotext[text_segment_address_code * 4 + 3] =  group[3]       & 0xff;
	} else {
		radiotext[text_segment_address_code * 2    ] = (group[3] >> 8) & 0xff;
		radiotext[text_segment_address_code * 2 + 1] =  group[3]       & 0xff;
	}
	radiotext_segment_flags |= (1 << text_segment_address_code);

	// Count how many valid segments we have.
	int valid_segments = 0;
	for (int segment_address = 0; segment_address < 16; segment_address++) {
		if (radiotext_segment_flags & (1 << segment_address)) {
			valid_segments++;
		} else {
			break;
		}
	}

	// Check for the end of the radiotext, indicated by a carriage return.
	int segment_width = (B ? 2 : 4);
	char *tail = (char *) std::memchr(radiotext, '\r', valid_segments * segment_width);

	// Special case: radiotext that take up the entire buffer is not
	// required to have a trailing carriage return.
	if (!tail && (valid_segments == 16)) {
		tail = radiotext + (16 * segment_width);
	}

	// If the radiotext is complete, report it.
	if (tail) {
		lout << "Radio Text " << (radiotext_AB_flag ? 'B' : 'A')
			<< ": " << std::string(radiotext, tail - radiotext)
			<< std::endl;
		send_message(4, std::string(radiotext, tail - radiotext));
	}
	
}

void parser_impl::decode_type3(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Application ID (ODA): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/


	if(B) {
		dout << "type 3B not implemented yet" << std::endl;
		return;
	}

	int application_group = (group[1] >> 1) & 0xf;
	int group_type        =  group[1] & 0x1;
	int message           =  group[2];
	int aid               =  group[3];

	lout << "aid group: " << application_group
		<< " " << (group_type ? 'B' : 'A');
	if((application_group == 8) && (group_type == false)) { // 8A
		int variant_code = (message >> 14) & 0x3;
		if(variant_code == 0) {
			int ltn  = (message >> 6) & 0x3f; // location table number
			bool afi = (message >> 5) & 0x1;  // alternative freq. indicator
			bool M   = (message >> 4) & 0x1;  // mode of transmission
			bool I   = (message >> 3) & 0x1;  // international
			bool N   = (message >> 2) & 0x1;  // national
			bool R   = (message >> 1) & 0x1;  // regional
			bool U   =  message       & 0x1;  // urban
			lout << "location table: " << ltn << " - "
				<< (afi ? "AFI-ON" : "AFI-OFF") << " - "
				<< (M   ? "enhanced mode" : "basic mode") << " - "
				<< (I   ? "international " : "")
				<< (N   ? "national " : "")
				<< (R   ? "regional " : "")
				<< (U   ? "urban" : "")
				<< " aid: " << aid << std::endl;

		} else if(variant_code==1) {
			int G   = (message >> 12) & 0x3;  // gap
			int sid = (message >>  6) & 0x3f; // service identifier
			int gap_no[4] = {3, 5, 8, 11};
			lout << "gap: " << gap_no[G] << " groups, SID: "
				<< sid << " ";
		}
	}
	lout << "message: " << message << " - aid: " << aid << std::endl;;
}

void parser_impl::decode_type4(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando RDS Clock-Time: "
          << std::hex << group[2] << " " << group[3] << std::endl;*/


	if(B) {
		dout << "type 4B not implemented yet" << std::endl;
		return;
	}

	unsigned int hours   = ((group[2] & 0x1) << 4) | ((group[3] >> 12) & 0x0f);
	unsigned int minutes =  (group[3] >> 6) & 0x3f;
	double local_time_offset = .5 * (group[3] & 0x1f);

	if((group[3] >> 5) & 0x1) {
		local_time_offset *= -1;
	}
	double modified_julian_date = ((group[1] & 0x03) << 15) | ((group[2] >> 1) & 0x7fff);

	unsigned int year  = int((modified_julian_date - 15078.2) / 365.25);
	unsigned int month = int((modified_julian_date - 14956.1 - int(year * 365.25)) / 30.6001);
	unsigned int day   =               modified_julian_date - 14956 - int(year * 365.25) - int(month * 30.6001);
	bool K = ((month == 14) || (month == 15)) ? 1 : 0;
	year += K;
	month -= 1 + K * 12;

	std::stringstream time;
	time << std::setfill('0');
	time << std::setw(2) << day << ".";
	time << std::setw(2) << month << ".";
	time << std::setw(4) << (1900 + year) << ", ";
	time << std::setw(2) << hours << ":";
	time << std::setw(2) << minutes << " (";
	time << std::fixed << std::showpos << std::setprecision(1) << local_time_offset << "h)";

	lout << "Clocktime: " << time.str() << std::endl;

	send_message(5,time.str());
}

void parser_impl::decode_type5(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Transparent Data Channel (TDC): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/


	dout << "type 5 not implemented yet" << std::endl;
}

void parser_impl::decode_type6(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando In-House Applications: "
          << std::hex << group[2] << " " << group[3] << std::endl;*/

	dout << "type 6 not implemented yet" << std::endl;

}

void parser_impl::decode_type7(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Radio Paging: "
          << std::hex << group[2] << " " << group[3] << std::endl;*/

	dout << "type 7 not implemented yet" << std::endl;
}

void parser_impl::decode_type8(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Traffic Message Channel (TMC): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/


	if(B) {
		dout << "type 8B not implemented yet" << std::endl;
		return;
	}
	bool T = (group[1] >> 4) & 0x1; // 0 = user message, 1 = tuning info
	bool F = (group[1] >> 3) & 0x1; // 0 = multi-group, 1 = single-group
	bool D = (group[2] >> 15) & 0x1; // 1 = diversion recommended

	if(T) { // tuning info
		lout << "#tuning info# ";
		int variant = group[1] & 0xf;
		if((variant > 3) && (variant < 10)) {
			lout << "variant: " << variant << " - "
				<< group[2] << " " << group[3] << std::endl;
		} else {
			lout << "invalid variant: " << variant << std::endl;
		}

	} else if(F || D) { // single-group or 1st of multi-group
		unsigned int dp_ci    =  group[1]        & 0x7;   // duration & persistence or continuity index
		bool sign             = (group[2] >> 14) & 0x1;   // event direction, 0 = +, 1 = -
		unsigned int extent   = (group[2] >> 11) & 0x7;   // number of segments affected
		unsigned int event    =  group[2]        & 0x7ff; // event code, defined in ISO 14819-2
		unsigned int location =  group[3];                // location code, defined in ISO 14819-3
		lout << "#user msg# ";
		if(F) {
			if (D) {
				lout << "diversion recommended, ";
			}
			lout << "single-grp, duration:" << tmc_duration[dp_ci][0];
		} else {
			lout << "multi-grp, continuity index:" << dp_ci;
		}
		int event_line = tmc_event_code_index[event][1];
		lout << ", extent:" << (sign ? "-" : "") << extent + 1 << " segments"
			<< ", event" << event << ":" << tmc_events[event_line][1]
			<< ", location:" << location << std::endl;

	} else { // 2nd or more of multi-group
		unsigned int ci = group[1] & 0x7;          // countinuity index
		bool sg = (group[2] >> 14) & 0x1;          // second group
		unsigned int gsi = (group[2] >> 12) & 0x3; // group sequence
		lout << "#user msg# multi-grp, continuity index:" << ci
			<< (sg ? ", second group" : "") << ", gsi:" << gsi;
		lout << ", free format: " << (group[2] & 0xfff) << " "
			<< group[3] << std::endl;
		// it's not clear if gsi=N-2 when gs=true
		if(sg) {
			no_groups = gsi;
		}
		free_format[gsi] = ((group[2] & 0xfff) << 12) | group[3];
		if(gsi == 0) {
			decode_optional_content(no_groups, free_format);
		}
	}
}

void parser_impl::decode_optional_content(int no_groups, unsigned long int *free_format){
	int label          = 0;
	int content        = 0;
	int content_length = 0;
	int ff_pointer     = 0;

	for (int i = no_groups; i == 0; i--){
		ff_pointer = 12 + 16;
		while(ff_pointer > 0){
			ff_pointer -= 4;
			label = (free_format[i] >> ff_pointer) & 0xf;
			content_length = optional_content_lengths[label];
			ff_pointer -= content_length;
			content = (free_format[i] >> ff_pointer) & ((1 << content_length) - 1);
			lout << "TMC optional content (" << label_descriptions[label]
				<< "):" << content << std::endl;
		}
	}
}

void parser_impl::decode_type9(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Emergency Warning System (EWS): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/
	
	dout << "type 9 not implemented yet" << std::endl;
}

void parser_impl::decode_type10(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Program Type Name (PTYN): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/

	dout << "type 10 not implemented yet" << std::endl;
}

void parser_impl::decode_type11(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Open Data Applications (ODA): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/

	dout << "type 11 not implemented yet" << std::endl;
}

void parser_impl::decode_type12(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Enhanced Other Networks (EON): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/

	dout << "type 12 not implemented yet" << std::endl;
}

void parser_impl::decode_type13(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Enhanced Other Networks (EON) Adicional: "
          << std::hex << group[2] << " " << group[3] << std::endl;*/

	dout << "type 13 not implemented yet" << std::endl;
}

void parser_impl::decode_type14(unsigned int *group, bool B){
	//comentario
	/*std::cout << "DECODER Procesando Additional Data Services (ADS): "
          << std::hex << group[2] << " " << group[3] << std::endl;*/



	bool tp_on               = (group[1] >> 4) & 0x01;
	char variant_code        = group[1] & 0x0f;
	unsigned int information = group[2];
	unsigned int pi_on       = group[3];

	char pty_on = 0;
	bool ta_on = 0;
	double af_1 = 0;
	double af_2 = 0;

	if (!B){
		switch (variant_code){
			case 0: // PS(ON)
			case 1: // PS(ON)
			case 2: // PS(ON)
			case 3: // PS(ON)
				ps_on[variant_code * 2    ] = (information >> 8) & 0xff;
				ps_on[variant_code * 2 + 1] =  information       & 0xff;
				lout << "PS(ON): ==>" << std::string(ps_on, 8) << "<==";
			break;
			case 4: // AF
				af_1 = 100.0 * (((information >> 8) & 0xff) + 875);
				af_2 = 100.0 * ((information & 0xff) + 875);
				lout << "AF:" << std::fixed << std::setprecision(2) << (af_1/1000) << "MHz " << (af_2/1000) << "MHz";
			break;
			case 5: // mapped frequencies
			case 6: // mapped frequencies
			case 7: // mapped frequencies
			case 8: // mapped frequencies
				af_1 = 100.0 * (((information >> 8) & 0xff) + 875);
				af_2 = 100.0 * ((information & 0xff) + 875);
				lout << "TN:" << std::fixed << std::setprecision(2) << (af_1/1000) << "MHz - ON:" << (af_2/1000) << "MHz";
			break;
			case 9: // mapped frequencies (AM)
				af_1 = 100.0 * (((information >> 8) & 0xff) + 875);
				af_2 = 9.0 * ((information & 0xff) - 16) + 531;
				lout << "TN:" << std::fixed << std::setprecision(2) << (af_1/1000) << "MHz - ON:" << int(af_2) << "kHz";
			break;
			case 10: // unallocated
			break;
			case 11: // unallocated
			break;
			case 12: // linkage information
				lout << "Linkage information: " << std::hex << std::setw(4) << information << std::dec;
			break;
			case 13: // PTY(ON), TA(ON)
				ta_on = information & 0x01;
				pty_on = (information >> 11) & 0x1f;
				lout << "PTY(ON):" << pty_table[int(pty_on)][pty_locale];
				if(ta_on) {
					lout << " - TA";
				}
			break;
			case 14: // PIN(ON)
				lout << "PIN(ON):" << std::hex << std::setw(4) << information << std::dec;
			break;
			case 15: // Reserved for broadcasters use
			break;
			default:
				dout << "invalid variant code:" << variant_code;
			break;
		}
	}
	if (pi_on){
		lout << " PI(ON):" << pi_on;
		if (tp_on) {
			lout << "-TP-";
		}
	}
	lout << std::endl;
}

void parser_impl::decode_type15(unsigned int *group, bool B){

	//comentario
	/*std::cout << "DECODER Procesando Datos Reservados para futuro uso: "
          << std::hex << group[2] << " " << group[3] << std::endl;*/


	dout << "type 15 not implemented yet" << std::endl;
}

//added
void parser_impl::decode_file_data(unsigned int *group, bool B) {
    
    static bool size_received = false;
    static std::vector<unsigned char> file_buffer;
    static std::vector<bool> received_flags;
    static bool archivo_completo = false;
    
    // ✅ NUEVA FLAG: Indica que ya se completaron las 10 transmisiones
    static bool lote_completado = false;
    
    unsigned int extension_code;
    static std::string extension;

	static std::string file_name_rx;

    static std::time_t timestamp_inicio_lote = 0;
    static std::time_t timestamp_fin_lote = 0;

    // ✅ BLOQUEO TEMPRANO: Si ya completamos el lote de 10, ignorar TODO hasta nuevo header
    if (lote_completado && group[0] != 0xFFFF) {
        // Silenciosamente ignorar data residual después de enviar ACK
        static int ignored_count = 0;
        ignored_count++;
        if (ignored_count % 100 == 1) {  // Mostrar cada 100 para no saturar logs
            std::cout << "Ignorando data residual post-ACK (total ignorado: " 
                      << ignored_count << " grupos)" << std::endl;
        }
        return;
    }

    if (group[0] == 0xFFFF) {
        // ✅ Nuevo header detectado - resetear TODO
        if (lote_completado) {
            std::cout << "\n =================================" << std::endl;
            std::cout << " NUEVO ARCHIVO DETECTADO" << std::endl;
            std::cout << " Reiniciando sistema completo" << std::endl;
            std::cout << " =================================\n" << std::endl;
        }
        
        

        extension_code = (group[1] >> 8) & 0xF;
        switch (extension_code) {
            case 0: extension = ".txt"; break;
            case 1: extension = ".png"; break;
            case 2: extension = ".jpg"; break;
            case 3: extension = ".pdf"; break;
            case 4: extension = ".bin"; break;
            case 5: extension = ".mp3"; break;
            case 6: extension = ".wav"; break;
            case 7: extension = ".html"; break;
			case 8: extension = ".mp4"; break;
            default: extension = ".dat"; break;
        }

        unsigned int high_bytes = group[2];
        unsigned int low_bytes = group[3];
        unsigned int new_size = (high_bytes << 16) | low_bytes;


		// Cada infoword es 16 bits → dos chars
		char name_bytes[9]; // 8 chars + null terminator

		name_bytes[0] = (group[4] >> 8) & 0xFF;
		name_bytes[1] = group[4] & 0xFF;

		name_bytes[2] = (group[5] >> 8) & 0xFF;
		name_bytes[3] = group[5] & 0xFF;

		name_bytes[4] = (group[6] >> 8) & 0xFF;
		name_bytes[5] = group[6] & 0xFF;

		name_bytes[6] = (group[7] >> 8) & 0xFF;
		name_bytes[7] = group[7] & 0xFF;

		name_bytes[8] = '\0';  // Terminar string

		file_name_rx = std::string(name_bytes);

		// Quitar caracteres nulos al final
		file_name_rx.erase(std::find(file_name_rx.begin(), file_name_rx.end(), '\0'), file_name_rx.end());

		// Imprimir nombre recibido
		std::cout << "Nombre del archivo recibido: \"" << file_name_rx << "\"" << std::endl;
		send_message(16, file_name_rx);

        

		//  CRÍTICO: Verificar si es un archivo DIFERENTE o el mismo
		bool es_archivo_diferente = (new_size != total_file_size);
		
		//  Si ya completamos el lote y es el MISMO archivo, IGNORAR
		if (lote_completado && !es_archivo_diferente) {
			std::cout << "\n=================================" << std::endl;
			std::cout << " HEADER RESIDUAL IGNORADO" << std::endl;
			std::cout << " Mismo archivo (" << new_size << " bytes)" << std::endl;
			std::cout << " Lote ya completado, esperando archivo diferente" << std::endl;
			std::cout << " =================================\n" << std::endl;
			return;  //  SALIR SIN PROCESAR
		}
		
		//  Si llegamos aquí, es un archivo DIFERENTE o el primer archivo
		if (lote_completado && es_archivo_diferente) {
			std::cout << "\n =================================" << std::endl;
			std::cout << " NUEVO ARCHIVO DETECTADO" << std::endl;
			std::cout << " Tamaño anterior: " << total_file_size << " bytes" << std::endl;
			std::cout << " Tamaño nuevo: " << new_size << " bytes" << std::endl;
			std::cout << " Reiniciando sistema completo" << std::endl;
			std::cout << " =================================\n" << std::endl;
			
			//  Reset completo para nuevo archivo
			lote_completado = false;

			std::cout << "🔄 Reseteando contador visual del panel RDS" << std::endl;
   			send_message(14, "0");
		}


        std::cout << "Inicio del archivo detectado. Tamaño: " << new_size << " bytes." << std::endl;

        if ((!size_received || new_size != total_file_size) || completado) {
            total_file_size = new_size;
            file_buffer = std::vector<unsigned char>(total_file_size, 0);
            received_flags = std::vector<bool>((total_file_size + 13) / 14, false);
            archivo_completo = false;
            std::cout << "→ Nueva transmisión detectada. Reiniciando buffers." << std::endl;
            completado = false;
            tiempo_iniciado = false;

            if (transmisiones_completas == 0) {
                std::ofstream clear_log("bloques_logs.txt", std::ios::trunc);
                clear_log.close();
                std::cout << "bloques_logs.txt limpiado para nuevo lote." << std::endl;
            }

            tiempo_inicio = Clock::now();
            tiempo_iniciado = true;
            std::cout << ">>> [HEADER] Tiempo de inicio registrado desde header 0xFFFF." << std::endl;
            
            if (transmisiones_completas == 0 && timestamp_inicio_lote == 0) {
                timestamp_inicio_lote = std::time(nullptr);
            }
        } else {
            std::cout << "→ Continuando transmisión anterior. Avance parcial preservado." << std::endl;
        }

        size_received = true;
        return;
    }

    // ✅ Verificación: Si no hay header, ignorar
    if (!size_received) {
        return;
    }

    // ✅ CRÍTICO: Si ya completamos 10 transmisiones, ignorar data
    if (lote_completado) {
        return;
    }

    // EXTRAER EL ÍNDICE DE 20 BITS
    unsigned int current_index = group[0] & 0xFFFF;

    // EXTRAER LOS 14 BYTES DE DATA
    unsigned char byte0 = (group[1] >> 8) & 0xFF;
    unsigned char byte1 = group[1] & 0xFF;
    unsigned char byte2 = (group[2] >> 8) & 0xFF;
    unsigned char byte3 = group[2] & 0xFF;
    unsigned char byte4 = (group[3] >> 8) & 0xFF;
    unsigned char byte5 = group[3] & 0xFF;
    unsigned char byte6 = (group[4] >> 8) & 0xFF;
    unsigned char byte7 = group[4] & 0xFF;
    unsigned char byte8 = (group[5] >> 8) & 0xFF;
    unsigned char byte9 = group[5] & 0xFF;
    unsigned char byte10 = (group[6] >> 8) & 0xFF;
    unsigned char byte11 = group[6] & 0xFF;
    unsigned char byte12 = (group[7] >> 8) & 0xFF;
    unsigned char byte13 = group[7] & 0xFF;

    size_t byte_offset = current_index * 14;
    if (byte_offset >= file_buffer.size()) {
        std::cerr << "Advertencia: índice de grupo fuera de rango (offset=" << byte_offset << ")" << std::endl;
        return;
    }

    if (!received_flags[current_index]) {
        if (!tiempo_iniciado) {
            std::cerr << "⚠️ ADVERTENCIA: Timer no iniciado, posible pérdida de header." << std::endl;
            tiempo_inicio = Clock::now();
            tiempo_iniciado = true;
        }

        if (byte_offset + 0 < file_buffer.size()) file_buffer[byte_offset + 0] = byte0;
        if (byte_offset + 1 < file_buffer.size()) file_buffer[byte_offset + 1] = byte1;
        if (byte_offset + 2 < file_buffer.size()) file_buffer[byte_offset + 2] = byte2;
        if (byte_offset + 3 < file_buffer.size()) file_buffer[byte_offset + 3] = byte3;
        if (byte_offset + 4 < file_buffer.size()) file_buffer[byte_offset + 4] = byte4;
        if (byte_offset + 5 < file_buffer.size()) file_buffer[byte_offset + 5] = byte5;
        if (byte_offset + 6 < file_buffer.size()) file_buffer[byte_offset + 6] = byte6;
        if (byte_offset + 7 < file_buffer.size()) file_buffer[byte_offset + 7] = byte7;
        if (byte_offset + 8 < file_buffer.size()) file_buffer[byte_offset + 8] = byte8;
        if (byte_offset + 9 < file_buffer.size()) file_buffer[byte_offset + 9] = byte9;
        if (byte_offset + 10 < file_buffer.size()) file_buffer[byte_offset + 10] = byte10;
        if (byte_offset + 11 < file_buffer.size()) file_buffer[byte_offset + 11] = byte11;
        if (byte_offset + 12 < file_buffer.size()) file_buffer[byte_offset + 12] = byte12;
        if (byte_offset + 13 < file_buffer.size()) file_buffer[byte_offset + 13] = byte13;

        received_flags[current_index] = true;

        //std::cout << "Fragmento " << current_index << " recibido correctamente. Offset base: " << byte_offset << std::endl;
    } else {
        std::cout << "Fragmento duplicado ignorado: " << current_index << std::endl;
    }

    // Calcular porcentaje real basado en bytes almacenados
    size_t bytes_recibidos = 0;
    for (size_t i = 0; i < received_flags.size(); ++i) {
        if (received_flags[i]) {
            size_t offset = i * 14;
            for (int j = 0; j < 14 && (offset + j) < total_file_size; ++j)
                bytes_recibidos++;
        }
    }

    float porcentaje = (bytes_recibidos * 100.0f) / total_file_size;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << porcentaje;

    //std::cout << ">> Avance: " << porcentaje << "% (" << bytes_recibidos << " / " << total_file_size << " bytes)\n";

    send_message(13, oss.str());

	
    std::ostringstream bytes_msg;
    bytes_msg << bytes_recibidos << "/" << total_file_size;
    send_message(15, bytes_msg.str());
	

    if (!archivo_completo && bytes_recibidos == total_file_size) {
        tiempo_fin = Clock::now();
        auto duracion_ms = std::chrono::duration_cast<std::chrono::milliseconds>(tiempo_fin - tiempo_inicio).count();
        float duracion_seg = duracion_ms / 1000.0f;

        std::cout << "Archivo recibido COMPLETAMENTE (100%)." << std::endl;
        std::cout << ">>> Tiempo total de reconstrucción: " << duracion_seg << " segundos." << std::endl;
        
        std::ostringstream filename;
        filename << file_name_rx<<	"_" << total_file_size << "bytes" << extension;
        std::ofstream output_file(filename.str(), std::ios::binary);
        output_file.write(reinterpret_cast<const char*>(file_buffer.data()), file_buffer.size());
        output_file.flush();
        output_file.close();
        std::cout << "Archivo reconstruido y guardado como " << filename.str() << std::endl;

        tiempos_recepcion.push_back(duracion_seg);
        transmisiones_completas++;

        std::cout << "\n =============================" << std::endl;
        std::cout << " Transmisión #" << transmisiones_completas << " completada" << std::endl;
        std::cout << " Progreso del lote: " << transmisiones_completas << "/10" << std::endl;
        std::cout << " =============================\n" << std::endl;

        std::ostringstream tss;
        tss << transmisiones_completas;
        send_message(14, tss.str());

        if (transmisiones_completas == 10) {
            std::cout << "\n =================================" << std::endl;
            std::cout << " LOTE DE 10 TRANSMISIONES COMPLETO" << std::endl;
            std::cout << " =================================\n" << std::endl;
            
            timestamp_fin_lote = std::time(nullptr);

            // Calcular promedio de tiempos
            float tiempo_promedio = 0.0f;
            float tiempo_min = tiempos_recepcion[0];
            float tiempo_max = tiempos_recepcion[0];
            
            for (int i = 0; i < 10; ++i) {
                tiempo_promedio += tiempos_recepcion[i];
                if (tiempos_recepcion[i] < tiempo_min) tiempo_min = tiempos_recepcion[i];
                if (tiempos_recepcion[i] > tiempo_max) tiempo_max = tiempos_recepcion[i];
            }
            tiempo_promedio /= 10.0f;

            // Guardar archivo de tiempos (TXT)
            std::ostringstream tiempo_filename;
            tiempo_filename << "tiempos_recepcion_" << total_file_size << "bytes.txt";
            std::ofstream tiempo_file(tiempo_filename.str());

            char buf_inicio[100];
            char buf_fin[100];
            std::strftime(buf_inicio, sizeof(buf_inicio), "%Y-%m-%d %H:%M:%S", std::localtime(&timestamp_inicio_lote));
            std::strftime(buf_fin, sizeof(buf_fin), "%Y-%m-%d %H:%M:%S", std::localtime(&timestamp_fin_lote));

            tiempo_file << "Archivo: output_file_received_" << total_file_size << "bytes" << extension << "\n";
            tiempo_file << "Inicio del lote: " << buf_inicio << "\n";
            tiempo_file << "Fin del lote:    " << buf_fin << "\n";
            tiempo_file << "─────────────────────────────────────────\n";
            tiempo_file << "Tiempo promedio: " << std::fixed << std::setprecision(2) 
                        << tiempo_promedio << " s\n";
            tiempo_file << "Tiempo mínimo:   " << tiempo_min << " s\n";
            tiempo_file << "Tiempo máximo:   " << tiempo_max << " s\n";
            tiempo_file << "─────────────────────────────────────────\n";

            for (int i = 0; i < 10; ++i) {
                tiempo_file << "Transmisión " << std::setw(2) << (i + 1) << ": " 
                            << tiempos_recepcion[i] << " s\n";
            }
            tiempo_file.close();
            std::cout << "✅ Tiempos guardados: " << tiempo_filename.str() << std::endl;


            // ✅✅✅ ACTIVAR FLAG DE LOTE COMPLETADO
            std::cout << "\n🔒 =================================" << std::endl;
            std::cout << "🔒 BLOQUEANDO RECEPCIONES FUTURAS" << std::endl;
            std::cout << "🔒 Esperando próximo archivo..." << std::endl;
            std::cout << "🔒 =================================\n" << std::endl;
            
            lote_completado = true;  // ✅ Bloquear procesamiento futuro
            
            // Reset para el próximo archivo
            transmisiones_completas = 0;
            tiempos_recepcion.clear();
            timestamp_inicio_lote = 0;
            tiempo_iniciado = false;
            completado = false;
            size_received = false;
            archivo_completo = true;
            
            std::cout << "🔄 Contadores internos reseteados" << std::endl;
            std::cout << "📊 transmisiones_completas = " << transmisiones_completas << std::endl;
            std::cout << "🔒 lote_completado = true (bloqueando data)\n" << std::endl;

            // Envio ack_sent
            {
                int sock = socket(AF_INET, SOCK_DGRAM, 0);
                if (sock >= 0) {
                    // Notificar PRIMERO al RX Manager
					sockaddr_in rx_manager_addr{};
					rx_manager_addr.sin_family = AF_INET;
					rx_manager_addr.sin_port = htons(47001);
					inet_pton(AF_INET, "127.0.0.1", &rx_manager_addr.sin_addr);

					auto now = std::chrono::system_clock::now();
					auto now_c = std::chrono::system_clock::to_time_t(now);
					char timestamp[100];
					std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%S-05:00", std::localtime(&now_c));

					std::ostringstream rx_msg;
					rx_msg << "{\"event\":\"rx_ack_sent\""
						<< ",\"timestamp\":\"" << timestamp << "\""
						<< ",\"bytes\":" << file_buffer.size()
						<< ",\"transmisiones\":10}";

					sendto(sock, rx_msg.str().c_str(), rx_msg.str().size(), 0,
						(sockaddr*)&rx_manager_addr, sizeof(rx_manager_addr));
					std::cout << "[ACK] Notificado al RX Manager: " << rx_msg.str() << std::endl;


					close(sock);
                } else {
                    std::cerr << "[ACK] No se pudo crear socket UDP\n";
                }
            }

            // Post-procesamiento
            {
                std::ostringstream json_input;
                json_input << "{"
                           << "\"timestamp_inicio\":\"" << buf_inicio << "\","
                           << "\"timestamp_fin\":\"" << buf_fin << "\","
                           << "\"extension\":\"" << extension << "\","
                           << "\"bytes\":" << file_buffer.size() << ","
                           << "\"file_size\":" << total_file_size << "," 
                           << "\"tiempo_promedio\":" << tiempo_promedio
                           << "}";

                std::string cmd = std::string("python3 ") + RX_POSTPROC + " '" 
                                  + json_input.str() + "'";
                
                std::cout << "\n━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━\n";
                std::cout << " EJECUTANDO ANÁLISIS DE BLOQUES\n";
                std::cout << "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━\n";
                
                FILE* p = popen(cmd.c_str(), "r");
                if (p) {
                    char buffer[512];
                    while (fgets(buffer, sizeof(buffer), p) != nullptr) {
                        std::cout << buffer;
                    }
                    int exit_code = pclose(p);
                    if (exit_code != 0) {
                        std::cerr << " Script terminó con código: " << exit_code << std::endl;
                    }
                } else {
                    std::cerr << " Error ejecutando " << RX_POSTPROC << std::endl;
                }
                std::cout << "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━\n";
            }
            
            std::cout << "\n⏳ Sistema en ESPERA de header 0xFFFF del próximo archivo\n" << std::endl;
        }

        // ✅ Resetear flags para siguiente transmisión del MISMO archivo
        archivo_completo = true;
        tiempo_iniciado = false;
        completado = true;
        
        // ✅ Reiniciar buffers para próxima transmisión (si no completamos las 10)
        if (!lote_completado) {
            std::cout << "🔄 Preparando para siguiente transmisión del mismo archivo...\n" << std::endl;
            archivo_completo = false;
            received_flags = std::vector<bool>((total_file_size + 13) / 14, false);
        }
    }
}



//added

void parser_impl::parse(pmt::pmt_t pdu) {
	if(!pmt::is_pair(pdu)) {
		dout << "wrong input message (not a PDU)" << std::endl;
		return;
	}

	//pmt::pmt_t meta = pmt::car(pdu);  // meta is currently not in use
	pmt::pmt_t vec = pmt::cdr(pdu);

	if(!pmt::is_blob(vec)) {
		dout << "input PDU message has wrong type (not u8)" << std::endl;
		return;
	}
	if(pmt::blob_length(vec) != 24) {  // 8 data + 4 offset chars (ABCD)
		dout << "input PDU message has wrong size ("
			<< pmt::blob_length(vec) << ")" << std::endl;
		return;
	}

	unsigned char *bytes = (unsigned char *)pmt::blob_data(vec);
	unsigned int group[8];
	group[0] = bytes[1] | (((unsigned int)(bytes[0])) << 8U);
	group[1] = bytes[3] | (((unsigned int)(bytes[2])) << 8U);
	group[2] = bytes[5] | (((unsigned int)(bytes[4])) << 8U);
	group[3] = bytes[7] | (((unsigned int)(bytes[6])) << 8U);
	group[4] = bytes[9] | (((unsigned int)(bytes[8])) << 8U);
	group[5] = bytes[11] | (((unsigned int)(bytes[10])) << 8U);
	group[6] = bytes[13] | (((unsigned int)(bytes[12])) << 8U);
	group[7] = bytes[15] | (((unsigned int)(bytes[14])) << 8U);

	// TODO: verify offset chars are one of: "ABCD", "ABcD"

	//unsigned int group_type = (unsigned int)((group[0] >> 12) & 0xf);
	unsigned int group_type = 12;
	bool ab = (group[0] >> 11 ) & 0x1;
	

	switch (group_type) {
		case 0:
			decode_type0(group, ab);
			break;
		case 1:
			decode_type1(group, ab);
			break;
		case 2:
			decode_type2(group, ab);
			break;
		case 3:
			decode_type3(group, ab);
			break;
		case 4:
			decode_type4(group, ab);
			break;
		case 5:
			decode_type5(group, ab);
			break;
		case 6:
			decode_type6(group, ab);
			break;
		case 7:
			decode_type7(group, ab);
			break;
		case 8:
			decode_type8(group, ab);
			break;
		case 9:
			decode_type9(group, ab);
			break;
		case 10:
			decode_type10(group, ab);
			break;
		case 11:
			decode_type11(group, ab);
			break;
		case 12:
			decode_file_data(group, ab);
			break;
		case 13:
			decode_type13(group, ab);
			break;
		case 14:
			decode_type14(group, ab);
			break;
		case 15:
			decode_type15(group, ab);
			break;
	}

	#define HEX(a) std::hex << std::setfill('0') << std::setw(4) << long(a) << std::dec
	for(int i = 0; i < 4; i++) {
		dout << "  " << HEX(group[i]);
	}
	dout << std::endl;
}
