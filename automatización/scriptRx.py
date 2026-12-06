#!/usr/bin/env python3
"""
scriptRx.py - Analiza bloques_logs.txt filtrando por timestamps
Uso: python3 scriptRx.py '{"timestamp_inicio":"...", "timestamp_fin":"..."}'
"""

import sys
import json
from datetime import datetime
from pathlib import Path

def parse_timestamp(ts_str):
    """Convierte string de timestamp a datetime"""
    return datetime.strptime(ts_str, "%Y-%m-%d %H:%M:%S")

def analizar_bloques_en_rango(log_file, ts_inicio, ts_fin):
    """
    Analiza bloques_logs.txt solo en el rango de timestamps
    Returns: dict con estadísticas
    """
    total_bloques = 0
    bloques_correctos = 0
    bloques_errados = 0
    
    try:
        with open(log_file, 'r') as f:
            for line in f:
                if not line.startswith('['):
                    continue
                
                try:
                    timestamp_str = line[1:20]
                    log_time = datetime.strptime(timestamp_str, "%Y-%m-%d %H:%M:%S")
                    
                    if log_time < ts_inicio or log_time > ts_fin:
                        continue
                    
                    if 'Bloque correcto' in line:
                        bloques_correctos += 1
                        total_bloques += 1
                    elif 'Bloque incorrecto' in line:
                        bloques_errados += 1
                        total_bloques += 1
                        
                except (ValueError, IndexError):
                    continue
        
        if total_bloques == 0:
            return {
                'error': 'No se encontraron bloques en el rango de timestamps',
                'total': 0,
                'correctos': 0,
                'errados': 0,
                'porcentaje_error': 0.0
            }
        
        porcentaje_error = (bloques_errados / total_bloques) * 100
        
        return {
            'total': total_bloques,
            'correctos': bloques_correctos,
            'errados': bloques_errados,
            'porcentaje_error': round(porcentaje_error, 2),
            'porcentaje_correctos': round(100 - porcentaje_error, 2)
        }
        
    except FileNotFoundError:
        return {'error': 'bloques_logs.txt no encontrado'}

def main():
    if len(sys.argv) < 2:
        print("❌ Error: Se requiere JSON con timestamps", file=sys.stderr)
        sys.exit(1)
    
    try:
        data = json.loads(sys.argv[1])
        ts_inicio = parse_timestamp(data['timestamp_inicio'])
        ts_fin = parse_timestamp(data['timestamp_fin'])
        extension = data.get('extension', '.dat')
        bytes_total = data.get('bytes', 0)
        file_size = data.get("file_size", 0) 
        tiempo_promedio = data.get('tiempo_promedio', 0)
        
        # ✅ Nombres dinámicos con tamaño
        tiempo_file = f"tiempos_recepcion_{file_size}bytes.txt"
        
    except (json.JSONDecodeError, KeyError, ValueError) as e:
        print(f"❌ Error parseando JSON: {e}", file=sys.stderr)
        sys.exit(1)
    
    print(f"🔍 Analizando bloques_logs.txt...")
    print(f"   Rango: {ts_inicio} → {ts_fin}")
    
    stats = analizar_bloques_en_rango('bloques_logs.txt', ts_inicio, ts_fin)
    
    if 'error' in stats:
        print(f"⚠️  {stats['error']}")
        return
    
    # Mostrar resultados en consola
    print("\n" + "="*50)
    print("📊 RESULTADOS DEL ANÁLISIS")
    print("="*50)
    print(f"Archivo:              output_file_received_{file_size}bytes{extension}")
    print(f"Tamaño:               {bytes_total:,} bytes")
    print(f"Tiempo promedio RX:   {tiempo_promedio:.2f} s")
    print("-"*50)
    print(f"Total de bloques:     {stats['total']:,}")
    print(f"Bloques correctos:    {stats['correctos']:,} ({stats['porcentaje_correctos']:.2f}%)")
    print(f"Bloques errados:      {stats['errados']:,} ({stats['porcentaje_error']:.2f}%)")
    print("="*50)
    
    # ✅ Agregar estadísticas de bloques al TXT
    try:
        with open(tiempo_file, 'a') as f:
            f.write("─────────────────────────────────────────\n")
            f.write("ANÁLISIS DE BLOQUES RDS\n")
            f.write("─────────────────────────────────────────\n")
            f.write(f"Total de bloques:     {stats['total']:,}\n")
            f.write(f"Bloques correctos:    {stats['correctos']:,} ({stats['porcentaje_correctos']:.2f}%)\n")
            f.write(f"Bloques errados:      {stats['errados']:,} ({stats['porcentaje_error']:.2f}%)\n")
            f.write("─────────────────────────────────────────\n")
        print(f"✅ Estadísticas agregadas a: {tiempo_file}")
    except Exception as e:
        print(f"⚠️  Error escribiendo en {tiempo_file}: {e}")
    
    
    
    # Limpiar bloques_logs.txt después del análisis
    try:
        Path('bloques_logs.txt').unlink()
        print("🗑️  bloques_logs.txt eliminado")
    except FileNotFoundError:
        pass
    
    print()

if __name__ == '__main__':
    main()
