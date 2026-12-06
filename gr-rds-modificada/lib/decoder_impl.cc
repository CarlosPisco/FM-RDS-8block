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

#include "decoder_impl.h"
#include "constants.h"
#include <gnuradio/io_signature.h>

using namespace gr::rds;

#include <fstream>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <ctime>

#define NUM_BLOCKS 8

const int bits_per_block = 26;
const int bits_per_group = NUM_BLOCKS * bits_per_block;



decoder::sptr
decoder::make(bool log, bool debug) {
  return gnuradio::get_initial_sptr(new decoder_impl(log, debug));
}

decoder_impl::decoder_impl(bool log, bool debug)
	: gr::sync_block ("gr_rds_decoder",
			gr::io_signature::make (1, 1, sizeof(char)),
			gr::io_signature::make (0, 0, 0)),
	bit_counter(0),
	reg(0),
	log(log),
	debug(debug)
{
	set_output_multiple(bits_per_group);  // 1 RDS datagroup = 26*8
	message_port_register_out(pmt::mp("out"));
	enter_no_sync();
}

decoder_impl::~decoder_impl() {
}


////////////////////////// HELPER FUNCTIONS /////////////////////////

void decoder_impl::enter_no_sync() {
	presync = false;
	d_state = NO_SYNC;
}

void decoder_impl::enter_sync(unsigned int sync_block_number) {
	wrong_blocks_counter   = 0;
	blocks_counter         = 0;
	block_bit_counter      = 0;
	block_number           = (sync_block_number + 1) % NUM_BLOCKS;
	group_assembly_started = false;
	d_state                = SYNC;
}

/* see Annex B, page 64 of the standard */
unsigned int decoder_impl::calc_syndrome(unsigned long message,
		unsigned char mlen) {
	unsigned long reg = 0;
	unsigned int i;
	const unsigned long poly = 0x5B9;
	const unsigned char plen = 10;

	for (i = mlen; i > 0; i--)  {
		reg = (reg << 1) | ((message >> (i-1)) & 0x01);
		if (reg & (1 << plen)) reg = reg ^ poly;
	}
	for (i = plen; i > 0; i--) {
		reg = reg << 1;
		if (reg & (1<<plen)) reg = reg ^ poly;
	}
	return (reg & ((1<<plen)-1));	// select the bottom plen bits of reg
}

void decoder_impl::decode_group(unsigned int *group) {
	//comentario
	/*std::cout << "DECODER Grupo recibido: "
			  << " " << std::hex << group[0]
			  << " " << std::hex << group[1]
			  << " " << std::hex << group[2]
			  << " " << std::hex << group[3] 
			  << " " << std::hex << group[4] 
			  << " " << std::hex << group[5] 
			  << " " << std::hex << group[6] 
			  << " " << std::hex << group[7] 
			  << std::endl;*/

	// raw data bytes, as received from RDS.
	// 8 info bytes, followed by 4 RDS offset chars: ABCD/ABcD
	unsigned char bytes[NUM_BLOCKS*2 + NUM_BLOCKS];


	for (int i=0; i<NUM_BLOCKS; ++i){
		bytes[2*i] = (group[i]>>8U)& 0xffU;
		bytes[2*i + 1] = group[i] & 0xffU;
	}

	// RDS offset words
	unsigned int var = 0;

	for(int i = 2*NUM_BLOCKS; i < (3*NUM_BLOCKS); ++i){
		bytes[i] = offset_chars[var];
		var++;
	}

	

	pmt::pmt_t data(pmt::make_blob(bytes, NUM_BLOCKS*2 + NUM_BLOCKS));
	pmt::pmt_t meta(pmt::PMT_NIL);

	pmt::pmt_t pdu(pmt::cons(meta, data));  // make PDU: (metadata, data) pair
	message_port_pub(pmt::mp("out"), pdu);
}

int decoder_impl::work (int noutput_items,
		gr_vector_const_void_star &input_items,
		gr_vector_void_star &output_items)
{
	const bool *in = (const bool *) input_items[0];

	dout << "RDS data decoder at work: input_items = "
		<< noutput_items << ", /104 = "
		<< noutput_items / 104 << std::endl;

	int i=0,j;
	unsigned long bit_distance, block_distance;
	unsigned int block_calculated_crc, block_received_crc, checkword,dataword;
	unsigned int reg_syndrome;
	unsigned char offset_char('x');  // x = error while decoding the word offset

/* the synchronization process is described in Annex C, page 66 of the standard */
	while (i<noutput_items) {
		reg=(reg<<1)|in[i];		// reg contains the last 26 rds bits
		switch (d_state) {
			case NO_SYNC:
				reg_syndrome = calc_syndrome(reg,26);
				/*comment: Este codigo busca encontrar dos blqoues consecutivos con el mismo syndrome j 
				si se encuentran, significa que la señal esta correctamente alineada 
				y se llama a enter_sync j para setear valores*/

				for (j=0;j<NUM_BLOCKS+1;j++) {
					if (reg_syndrome==syndrome[j]) {
						if (!presync) {
							lastseen_offset=j;
							lastseen_offset_counter=bit_counter;
							presync=true;
						}
						else {
							bit_distance=bit_counter-lastseen_offset_counter; //esta resta es importante para poder ver si estan espaciados 26*
							if (offset_pos[lastseen_offset]>=offset_pos[j]) //el j sigue aumentando
								block_distance=offset_pos[j]+NUM_BLOCKS-offset_pos[lastseen_offset];
							else
								block_distance=offset_pos[j]-offset_pos[lastseen_offset];
							if ((block_distance*26)!=bit_distance) presync=false;
							else {
								lout << "@@@@@ Sync State Detected" << std::endl;
								enter_sync(j);
							}
						}
					break; //syndrome found, no more cycles
					}
				}
			break;
			case SYNC:
/* wait until 26 bits enter the buffer */
				if (block_bit_counter<25) block_bit_counter++;
				else {
					good_block=false;
					dataword=(reg>>10) & 0xffff;
					block_calculated_crc=calc_syndrome(dataword,16);
					checkword=reg & 0x3ff;  //los ultimos 10 bits
/* manage special case of C or C' offset word */
					/*if (block_number==2) {
						block_received_crc=checkword^offset_word[block_number];//bloque respecto al C normal
						if (block_received_crc==block_calculated_crc) {
							good_block=true;
							offset_char = 'C';
						} else {
							block_received_crc=checkword^offset_word[8]; // bloque con respecto [4] que es C´
							if (block_received_crc==block_calculated_crc) {
								good_block=true;
								offset_char = 'c';  // C' (C-Tag)
							} else {
								wrong_blocks_counter++;
								good_block=false;

							}
						}
					}
					else {*/
						block_received_crc=checkword^offset_word[block_number];
						if (block_received_crc==block_calculated_crc) {
							good_block=true;
							if (block_number==0) offset_char = 'A';
							else if (block_number==1) offset_char = 'B';
							else if (block_number==2) offset_char = 'C';
							else if (block_number==3) offset_char = 'D';
							else if (block_number==4) offset_char = 'E';
							else if (block_number==5) offset_char = 'F';
							else if (block_number==6) offset_char = 'G';
							else if (block_number==7) offset_char = 'H';
							
							// ✅ Obtener timestamp con milisegundos
							auto now = std::chrono::system_clock::now();
							auto now_c = std::chrono::system_clock::to_time_t(now);
							auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
								now.time_since_epoch()) % 1000;
							
							std::tm* now_tm = std::localtime(&now_c);
							
							char time_buf1[100];
							std::strftime(time_buf1, sizeof(time_buf1), "%Y-%m-%d %H:%M:%S", now_tm);
							
							// Preparar mensaje con milisegundos
							std::stringstream msg;
							msg << "[" << time_buf1 << "." << std::setfill('0') << std::setw(3) << now_ms.count() << "] ";
							msg << "Bloque correcto"
								<< " con dataword = 0x" << std::hex << dataword
								<< ", offset estimado = " << offset_char << std::dec << std::endl;
							
							std::string log_message = msg.str();
							
							// Escribir en bloques_logs.txt (archivo temporal que se limpia)
							std::ofstream outfile("bloques_logs.txt", std::ios::app);
							if (outfile.is_open()) {
								outfile << log_message;
								outfile.close();
							}
							
						
							
						} else {
							wrong_blocks_counter++;
							good_block=false;
							
							// ✅ Obtener timestamp con milisegundos
							auto now = std::chrono::system_clock::now();
							auto now_c = std::chrono::system_clock::to_time_t(now);
							auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
								now.time_since_epoch()) % 1000;
							
							std::tm* now_tm = std::localtime(&now_c);
							
							char time_buf2[100];
							std::strftime(time_buf2, sizeof(time_buf2), "%Y-%m-%d %H:%M:%S", now_tm);
							
							// Preparar mensaje con milisegundos
							std::stringstream msg;
							msg << "[" << time_buf2 << "." << std::setfill('0') << std::setw(3) << now_ms.count() << "] ";
							msg << "Bloque incorrecto"
								<< " con dataword = 0x" << std::hex << dataword
								<< ", offset estimado = " << offset_char << std::dec << std::endl;
							
							std::string log_message = msg.str();
							
							// Escribir en bloques_logs.txt (archivo temporal que se limpia)
							std::ofstream outfile("bloques_logs.txt", std::ios::app);
							if (outfile.is_open()) {
								outfile << log_message;
								outfile.close();
							}
							
							
						}
					/*}*/



/* done checking CRC */
					if (block_number==0 && good_block) {
						group_assembly_started=true;
						group_good_blocks_counter=1;
					}
					if (group_assembly_started) {
						if (!good_block) group_assembly_started=false;
						else {
							group[block_number]=dataword;
							offset_chars[block_number] = offset_char;
							group_good_blocks_counter++;
						}
						if (group_good_blocks_counter==NUM_BLOCKS+1){
							//std::cout << "Grupo completo recibido y enviado a decode_group" << std::endl; //added
							decode_group(group);
							
						} 
					}
					block_bit_counter=0;
					block_number=(block_number+1) % NUM_BLOCKS; //sirve para saber que bloque rds me encuentro, para guardarlo correctamente en group
					blocks_counter++;
/* 1187.5 bps / 104 bits = 11.4 groups/sec, or 45.7 blocks/sec */
					if (blocks_counter==50) {
						if (wrong_blocks_counter>35) {
							lout << "@@@@@ Lost Sync (Got " << wrong_blocks_counter
								<< " bad blocks on " << blocks_counter
								<< " total)" << std::endl;
								std::cout << "Bloques malos: " << wrong_blocks_counter << " / 50" << std::endl;
							enter_no_sync();
						} else {
							lout << "@@@@@ Still Sync-ed (Got " << wrong_blocks_counter
								<< " bad blocks on " << blocks_counter
								<< " total)" << std::endl;
						}
						blocks_counter=0;
						wrong_blocks_counter=0;
					}
				}
			break;
			default:
				d_state=NO_SYNC;
			break;
		}
		i++;
		bit_counter++;
	}
	return noutput_items;
}
