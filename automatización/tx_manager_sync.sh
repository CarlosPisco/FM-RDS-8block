#!/bin/bash
#===============================================================================
# TX Manager v2.2 - Sin Timeouts por Tiempo Estimado
#===============================================================================
# MEJORAS v2.2:
# - Eliminados timeouts basados en tiempo estimado
# - TX corre indefinidamente hasta recibir ACK o interrupción manual
# - Simplificación de lógica de espera
# - Comunicación basada exclusivamente en eventos (ACK)
#===============================================================================

# ==================== CONFIGURACIÓN ====================
#BPSK_rds_tx
#qpsk_rds_tx
#RDS_8psk_only_tx
TX_SCRIPT="./RDS_8psk_only_tx.py"
TX_LOG_FILE="tx_manager.log"
RX_NOTIFY_IP="localhost"
RX_NOTIFY_PORT=47001         # tx_start, tx_complete
RX_PROGRESS_PORT=47003       # tx_in_progress (primer archivo)

# ✅ PUERTOS SEPARADOS
ACK_LISTEN_PORT=47000        # Parser ACK (crítico)
PROGRESS_LISTEN_PORT=47002   # Encoder tx_in_progress (informativo)

RETRY_DELAY=10
MAX_ATTEMPTS=3

# ==================== LISTA DE ARCHIVOS A TRANSMITIR ====================
FILES_TO_SEND=(
    "/home/carlos/Documentos/archivos/heart.png"
    "/home/carlos/Documentos/archivos/music.png"
    "/home/carlos/Documentos/archivos/top.png"
)

# ==================== VARIABLES GLOBALES ====================
FIRST_ACK_RECEIVED=false

# Directorio temporal para comunicación entre procesos
STATE_DIR="/tmp/tx_manager_$$"
mkdir -p "$STATE_DIR"
ACK_RECEIVED_FILE="$STATE_DIR/ack_received"
PROGRESS_LOG_FILE="$STATE_DIR/progress.log"

# ==================== FUNCIONES DE LOGGING ====================
log() {
    local level="${2:-INFO}"
    local timestamp=$(date '+%Y-%m-%d %H:%M:%S.%3N')
    local message="[$timestamp] [$level] $1"
    echo "$message"
}

# ==================== COMUNICACIÓN UDP ====================
send_notification() {
    local event="$1"
    local target_port="$2"
    shift 2
    local extra_data="$*"
    
    local timestamp=$(date -Iseconds)
    local json="{\"event\":\"$event\",\"timestamp\":\"$timestamp\"$extra_data}"
    
    echo "$json" | nc -u -w1 "$RX_NOTIFY_IP" "$target_port" 2>/dev/null
    
    log "📤 Notificación enviada al RX (puerto $target_port): $event"
}

# ==================== LISTENER DE tx_in_progress (PUERTO 47002) ====================
progress_listener() {
    local is_first_file="$1"
    
    log "📊 [Progress Listener] Iniciado en puerto $PROGRESS_LISTEN_PORT"
    
    while true; do
        # Verificar si ya recibimos el ACK (señal para terminar)
        if [[ -f "$ACK_RECEIVED_FILE" ]]; then
            log "📊 [Progress Listener] ACK recibido, finalizando..."
            break
        fi
        
        # Escuchar con timeout corto
        local progress_data=$(timeout 2 nc -u -l -p "$PROGRESS_LISTEN_PORT" 2>/dev/null)
        
        if [[ -n "$progress_data" ]]; then
            # Verificar que sea tx_in_progress
            if echo "$progress_data" | grep -q '"event":"tx_in_progress"'; then
                local tx_count=$(echo "$progress_data" | grep -o '"tx_count":[0-9]*' | cut -d':' -f2)
                
                # Log en archivo temporal
                echo "[$(date '+%H:%M:%S')] tx_in_progress #$tx_count" >> "$PROGRESS_LOG_FILE"
                
                if [[ "$is_first_file" == "true" ]] && [[ "$FIRST_ACK_RECEIVED" == "false" ]]; then
                    log "📊 [Progress] TX_IN_PROGRESS #$tx_count recibido → Reenviando al puerto $RX_PROGRESS_PORT"
                    
                    local file_size=$(echo "$progress_data" | grep -o '"file_size":[0-9]*' | cut -d':' -f2)
                    
                    # Enviar directamente al puerto de progress (47003)
                    local timestamp=$(date -Iseconds)
                    local json="{\"event\":\"tx_in_progress\",\"timestamp\":\"$timestamp\",\"tx_count\":$tx_count,\"file_size\":${file_size:-0}}"
                    echo "$json" | nc -u -w1 "$RX_NOTIFY_IP" "$RX_PROGRESS_PORT" 2>/dev/null
                    
                    log "   ✅ Enviado a puerto $RX_PROGRESS_PORT"
                else
                    log "📊 [Progress] TX_IN_PROGRESS #$tx_count recibido (informativo, no reenviado)"
                fi
            fi
        fi
    done
    
    log "📊 [Progress Listener] Finalizado"
}

# ==================== WAIT FOR ACK (SIN TIMEOUT) ====================
wait_for_ack() {
    local tx_pid=$1
    local is_first_file=$2
    local start_time=$(date +%s)
    
    log "⏳ Esperando ACK del Parser..."
    log "   Puerto ACK (crítico):      $ACK_LISTEN_PORT"
    log "   Puerto Progress (info):    $PROGRESS_LISTEN_PORT"
    log "   ⚠️  SIN TIMEOUT - Esperando indefinidamente hasta ACK"
    
    # Verificar que netcat está disponible
    if ! command -v nc &> /dev/null; then
        log "❌ ERROR: netcat (nc) no está instalado" "ERROR"
        return 1
    fi
    
    # ✅ INICIAR PROGRESS LISTENER EN BACKGROUND
    progress_listener "$is_first_file" &
    local progress_pid=$!
    log "   Progress Listener iniciado (PID: $progress_pid)"
    
    local ack_received=0
    local last_progress_time=$start_time
    
    # ✅ LOOP INFINITO: ESPERA HASTA RECIBIR ACK
    while true; do
        # Leer SOLO del puerto de ACK
        local ack_data=$(timeout 1 nc -u -l -p "$ACK_LISTEN_PORT" 2>/dev/null)
        
        if [[ -n "$ack_data" ]]; then
            local elapsed=$(($(date +%s) - start_time))
            log "   📨 Datos recibidos en puerto ACK ($ACK_LISTEN_PORT) después de ${elapsed}s"
            
            # Verificar que sea ACK válido
            if echo "$ack_data" | grep -q '"status":"complete"'; then
                ack_received=1
                log "   ✅ ACK VÁLIDO detectado!"
                
                # Marcar que recibimos el primer ACK
                if [[ "$is_first_file" == "true" ]]; then
                    FIRST_ACK_RECEIVED=true
                    log "   🎯 PRIMER ACK RECIBIDO"
                fi
                
                # Señal para terminar el progress listener
                touch "$ACK_RECEIVED_FILE"
                
                # Matar proceso TX inmediatamente
                if [[ -n "$tx_pid" ]] && kill -0 "$tx_pid" 2>/dev/null; then
                    log "🛑 Deteniendo proceso de transmisión (PID: $tx_pid)"
                    kill -TERM "$tx_pid" 2>/dev/null
                    sleep 1
                    if kill -0 "$tx_pid" 2>/dev/null; then
                        log "   Forzando con SIGKILL..."
                        kill -9 "$tx_pid" 2>/dev/null
                    fi
                    log "   ✓ Proceso TX detenido"
                fi
                
                break
            else
                log "   ⚠️  Datos recibidos en puerto ACK pero formato inválido" "WARNING"
                log "   Contenido: ${ack_data:0:100}..."
            fi
        fi
        
        # Verificar si el proceso TX sigue vivo
        if [[ -n "$tx_pid" ]] && ! kill -0 "$tx_pid" 2>/dev/null; then
            log "⚠️  Proceso TX terminó inesperadamente" "WARNING"
            break
        fi
        
        # Mostrar progreso cada 10 segundos
        local current_time=$(date +%s)
        local elapsed=$((current_time - start_time))
        
        if [[ $((current_time - last_progress_time)) -ge 10 ]]; then
            # Mostrar resumen de tx_in_progress recibidos
            local progress_count=$(grep -c "tx_in_progress" "$PROGRESS_LOG_FILE" 2>/dev/null || echo 0)
            
            log "   Esperando... (${elapsed}s transcurridos)"
            if [[ $progress_count -gt 0 ]]; then
                log "   📊 Progreso: $progress_count eventos tx_in_progress recibidos"
            fi
            
            last_progress_time=$current_time
        fi
    done
    
    # Limpiar progress listener
    if kill -0 "$progress_pid" 2>/dev/null; then
        kill -TERM "$progress_pid" 2>/dev/null
        wait "$progress_pid" 2>/dev/null
    fi
    
    if [[ $ack_received -eq 1 ]]; then
        local elapsed=$(($(date +%s) - start_time))
        log "✅ ACK recibido después de ${elapsed}s"
        
        # Parsear datos del ACK
        local bytes=$(echo "$ack_data" | grep -o '"bytes":[0-9]*' | cut -d':' -f2)
        local secs_avg=$(echo "$ack_data" | grep -o '"secs_avg":[0-9.]*' | cut -d':' -f2)
        local extension=$(echo "$ack_data" | grep -o '"extension":"[^"]*"' | cut -d'"' -f4)
        
        log "   Bytes: ${bytes:-N/A}, Tiempo promedio: ${secs_avg:-N/A}s, Ext: ${extension:-N/A}"
        
        # Mostrar resumen final de progress
        local total_progress=$(grep -c "tx_in_progress" "$PROGRESS_LOG_FILE" 2>/dev/null || echo 0)
        if [[ $total_progress -gt 0 ]]; then
            log "   📊 Total tx_in_progress recibidos: $total_progress"
        fi
        
        return 0
    else
        log "❌ Proceso TX terminó sin recibir ACK" "ERROR"
        return 1
    fi
}

# ==================== TRANSMISIÓN DE ARCHIVOS ====================
transmit_file() {
    local filepath="$1"
    local attempt="${2:-1}"
    local is_last="${3:-false}"
    local is_first="${4:-false}"
    
    # Verificar que el archivo existe
    if [[ ! -f "$filepath" ]]; then
        log "❌ Error: Archivo no encontrado: $filepath" "ERROR"
        return 1
    fi
    
    local filename=$(basename "$filepath")
    local file_size=$(stat -f%z "$filepath" 2>/dev/null || stat -c%s "$filepath" 2>/dev/null)
    local file_size_kb=$((file_size / 1024))
    
    log "══════════════════════════════════════════════════════════"
    log "INICIANDO TRANSMISIÓN #$attempt"
    log "══════════════════════════════════════════════════════════"
    log "Archivo: $filename"
    log "Tamaño: $file_size bytes (${file_size_kb} KB)"
    log "Ruta: $filepath"
    if [[ "$is_first" == "true" ]]; then
        log "🎯 PRIMER ARCHIVO - tx_in_progress se reenviará al puerto $RX_PROGRESS_PORT"
    fi
    if [[ "$is_last" == "true" ]]; then
        log "⚠️  ÚLTIMO ARCHIVO"
    fi
    log "⏰ TX correrá indefinidamente hasta recibir ACK (sin timeout)"
    log "══════════════════════════════════════════════════════════"
    
    # Limpiar archivos de estado
    rm -f "$ACK_RECEIVED_FILE"
    > "$PROGRESS_LOG_FILE"
    
    # Notificar al RX que va a empezar transmisión (puerto 47001)
    send_notification "tx_start" "$RX_NOTIFY_PORT" ",\"filename\":\"$filename\",\"bytes\":$file_size,\"attempt\":$attempt,\"is_last\":$is_last"
    
    # Dar tiempo al RX para estabilizarse si es un reintento
    if [[ $attempt -gt 1 ]]; then
        local stabilization_time=5
        log "⏸️  Esperando ${stabilization_time}s para estabilización del RX..."
        sleep $stabilization_time
    fi
    
    # Iniciar transmisión GNU Radio
    log "🚀 Iniciando 10 transmisiones consecutivas del mismo archivo..."
    log "   Encoder enviará tx_in_progress al puerto $PROGRESS_LISTEN_PORT"
    log "   TX Manager reenviará al puerto $RX_PROGRESS_PORT (solo primer archivo)"
    log "   Parser enviará ACK al puerto $ACK_LISTEN_PORT"
    
    # Ejecutar y capturar salida
    local tx_error_log="/tmp/tx_error_$$.log"
    python3 "$TX_SCRIPT" --filepath "$filepath" > "$tx_error_log" 2>&1 &
    local tx_pid=$!
    
    # Esperar un momento para ver si el proceso inicia correctamente
    sleep 2
    
    # Verificar si el proceso sigue vivo
    if ! kill -0 "$tx_pid" 2>/dev/null; then
        log "❌ ERROR: El proceso de transmisión terminó inmediatamente" "ERROR"
        log "   Revisando log de errores..." "ERROR"
        
        if [[ -f "$tx_error_log" ]]; then
            log "   --- Inicio del error ---" "ERROR"
            while IFS= read -r line; do
                log "   $line" "ERROR"
            done < "$tx_error_log"
            log "   --- Fin del error ---" "ERROR"
        fi
        
        rm -f "$tx_error_log"
        return 1
    fi
    
    log "Proceso TX iniciado (PID: $tx_pid)"
    
    # Esperar ACK (sin timeout - indefinidamente)
    if wait_for_ack "$tx_pid" "$is_first"; then
        rm -f "/tmp/tx_error_$$.log"
        
        # Enviar tx_complete al puerto 47001
        send_notification "tx_complete" "$RX_NOTIFY_PORT" ",\"filename\":\"$filename\",\"is_last\":$is_last"
        log "══════════════════════════════════════════════════════════"
        log "✅ TRANSMISIÓN EXITOSA: $filename"
        if [[ "$is_last" == "true" ]]; then
            log "   🏁 ÚLTIMO ARCHIVO COMPLETADO"
        fi
        log "══════════════════════════════════════════════════════════"
        return 0
    else
        rm -f "/tmp/tx_error_$$.log"
        
        log "══════════════════════════════════════════════════════════"
        log "❌ TRANSMISIÓN FALLIDA: $filename (no ACK)"
        log "══════════════════════════════════════════════════════════"
        return 1
    fi
}

# ==================== PROCESAMIENTO DE COLA ====================
process_file_queue() {
    local total_files=${#FILES_TO_SEND[@]}
    
    log "📋 Archivos en cola: $total_files"
    
    local idx=1
    for filepath in "${FILES_TO_SEND[@]}"; do
        log "   $idx. $(basename "$filepath")"
        ((idx++))
    done
    
    log "══════════════════════════════════════════════════════════"
    
    # Contadores
    local successful=0
    local failed=0
    declare -a successful_files
    declare -a failed_files
    
    # Procesar cada archivo
    local file_idx=1
    for filepath in "${FILES_TO_SEND[@]}"; do
        # Detectar si es el último archivo
        local is_last="false"
        if [[ $file_idx -eq $total_files ]]; then
            is_last="true"
        fi
        
        # Detectar si es el primer archivo
        local is_first="false"
        if [[ $file_idx -eq 1 ]]; then
            is_first="true"
        fi
        
        log ""
        log "══════════════════════════════════════════════════════════"
        log "ARCHIVO $file_idx/$total_files: $(basename "$filepath")"
        if [[ "$is_first" == "true" ]]; then
            log "   🎯 PRIMER ARCHIVO"
        fi
        if [[ "$is_last" == "true" ]]; then
            log "   ⚠️  ÚLTIMO ARCHIVO DE LA COLA"
        fi
        log "══════════════════════════════════════════════════════════"
        log ""
        
        # Intentar transmisión con reintentos
        local attempt=1
        local success=0
        
        while [[ $attempt -le $MAX_ATTEMPTS ]]; do
            if transmit_file "$filepath" "$attempt" "$is_last" "$is_first"; then
                successful_files+=("$(basename "$filepath")")
                ((successful++))
                success=1
                break
            else
                if [[ $attempt -lt $MAX_ATTEMPTS ]]; then
                    log "⚠️  Intento $attempt/$MAX_ATTEMPTS fallido, reintentando en ${RETRY_DELAY}s..."
                    sleep $RETRY_DELAY
                    ((attempt++))
                else
                    log "❌ Archivo $(basename "$filepath") falló después de $MAX_ATTEMPTS intentos" "ERROR"
                    failed_files+=("$(basename "$filepath")")
                    ((failed++))
                    break
                fi
            fi
        done
        
        # Pausa entre archivos
        if [[ $file_idx -lt $total_files ]]; then
            local pause=5
            log ""
            log "⏸️  Pausa de ${pause}s antes del siguiente archivo..."
            log ""
            sleep $pause
        fi
        
        ((file_idx++))
    done
    
    # Resumen final
    log ""
    log "══════════════════════════════════════════════════════════"
    log "RESUMEN DE TRANSMISIONES"
    log "══════════════════════════════════════════════════════════"
    log "✅ Exitosas: $successful/$total_files"
    for file in "${successful_files[@]}"; do
        log "   • $file"
    done
    
    log ""
    log "❌ Fallidas: $failed/$total_files"
    for file in "${failed_files[@]}"; do
        log "   • $file"
    done
    
    log "══════════════════════════════════════════════════════════"
}

# ==================== CLEANUP ====================
cleanup() {
    log ""
    log "⚠️  Interrupción de usuario detectada (Ctrl+C)"
    
    # Limpiar directorio de estado
    rm -rf "$STATE_DIR"
    
    log "TX Manager finalizado"
    log "══════════════════════════════════════════════════════════"
    exit 0
}

# ==================== MAIN ====================
main() {
    trap cleanup SIGINT SIGTERM
    
    log "══════════════════════════════════════════════════════════"
    log "TX MANAGER v2.2 INICIADO (SIN TIMEOUTS)"
    log "══════════════════════════════════════════════════════════"
    log "Script TX: $TX_SCRIPT"
    log "IP del RX: $RX_NOTIFY_IP"
    log "══════════════════════════════════════════════════════════"
    log "PUERTOS:"
    log "   • ACK del Parser:               $ACK_LISTEN_PORT (crítico)"
    log "   • Progress del Encoder:         $PROGRESS_LISTEN_PORT (escucha)"
    log "   • Notificaciones al RX Manager: $RX_NOTIFY_PORT"
    log "   • Progress al RX Manager:       $RX_PROGRESS_PORT (solo 1er archivo)"
    log "══════════════════════════════════════════════════════════"
    log "CONFIGURACIÓN:"
    log "   • ⏰ SIN TIMEOUTS - TX corre hasta recibir ACK"
    log "   • ❌ Tiempo estimado: ELIMINADO"
    log "   • ✅ Comunicación basada en eventos (ACK)"
    log "   • Máximo intentos por archivo: $MAX_ATTEMPTS"
    log "══════════════════════════════════════════════════════════"
    log ""
    log "✅ MEJORAS v2.2:"
    log "   • TX indefinido hasta ACK (sin timeout artificial)"
    log "   • Eliminado cálculo de tiempo estimado"
    log "   • Lógica simplificada de espera"
    log "   • Proceso TX se detiene SOLO al recibir ACK"
    log ""
    
    # Verificar que nc esté instalado
    if ! command -v nc &> /dev/null; then
        log "❌ Error: 'nc' (netcat) no está instalado. Instalar: sudo apt-get install netcat" "ERROR"
        exit 1
    fi
    
    # Verificar que hay archivos en la lista
    if [[ ${#FILES_TO_SEND[@]} -eq 0 ]]; then
        log "⚠️  No hay archivos configurados en FILES_TO_SEND" "WARNING"
        log "   Editar el script y agregar rutas en la sección FILES_TO_SEND=()" "WARNING"
        exit 1
    fi
    
    # Procesar cola de archivos
    process_file_queue
    
    log ""
    log "TX Manager finalizado"
    log "══════════════════════════════════════════════════════════"
    
    # Limpiar
    rm -rf "$STATE_DIR"
}

# Ejecutar main
main "$@"
