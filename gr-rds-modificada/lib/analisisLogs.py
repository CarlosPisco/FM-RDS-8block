from datetime import datetime

def analizar_bloques(path_archivo, inicio_str, fin_str):
    formato_fecha = "%Y-%m-%d %H:%M:%S"
    inicio = datetime.strptime(inicio_str, formato_fecha)
    fin = datetime.strptime(fin_str, formato_fecha)

    total = 0
    correctos = 0
    incorrectos = 0

    with open(path_archivo, 'r') as f:
        for linea in f:
            if not linea.startswith('['):
                continue  # Ignora líneas que no comienzan con timestamp

            try:
                timestamp_str = linea[1:20]  # Extrae la fecha entre los []
                timestamp = datetime.strptime(timestamp_str, formato_fecha)
            except ValueError:
                continue  # Salta líneas con formato de fecha inválido

            if inicio <= timestamp <= fin:
                total += 1
                if "Bloque correcto" in linea:
                    correctos += 1
                elif "Bloque incorrecto" in linea:
                    incorrectos += 1

    if total > 0:
        porcentaje_error = (incorrectos / total) * 100
    else:
        porcentaje_error = 0

    print("Resumen entre", inicio_str, "y", fin_str)
    print(f"Total de bloques: {total}")
    print(f"Bloques correctos: {correctos}")
    print(f"Bloques incorrectos: {incorrectos}")
    print(f"Porcentaje de error: {porcentaje_error:.2f}%")

# 🧪 Ejemplo de uso:
archivo_log = "bloques_logs.txt"
inicio_lote = "2025-09-01 09:50:41"
fin_lote = "2025-09-01 09:50:46"

analizar_bloques(archivo_log, inicio_lote, fin_lote)
