#!/bin/bash
#===============================================================================
# RX Manager v4.4 - Con Cuenta Regresiva Visible en Grace Periods
#===============================================================================
# MEJORAS v4.4:
# - Cuenta regresiva visible durante grace periods (1s, 2s, 3s...)
# - Grace period de reinicio tiene PRIORIDAD sobre tx_start
# - Mejor aislamiento de bloques entre reinicios
# - Logging más claro del estado del sistema
#===============================================================================

# ==================== CONFIGURACIÓN ====================
#BPSK_rds_rx
#qpsk_rds_rx
#RDS_8PSK_only_rx
RX_SCRIPT="./RDS_8PSK_only_rx.py"
BLOQUES_LOG_FILE="bloques_logs.txt"
RX_LOG_FILE="rx_manager.log"
RESTART_LOG="rx_restart_history.log"
NOTIFY_PORT=47001           # Para tx_start, tx_complete, rx_ack_sent
PROGRESS_PORT=47003         # Para tx_in_progress (primer archivo)
ACK_PORT=47000
TX_IP="localhost"

# ✅ PARÁMETROS SIMPLIFICADOS
SYNC_CHECK_INTERVAL=1              # Verificar cada 1 segundo
SLIDING_WINDOW_SIZE=100            # Ventana de análisis: últimos 100 bloques
CONSECUTIVE_BAD_THRESHOLD=40       # Reiniciar si ≥40 bloques consecutivos BAD
GRACE_PERIOD_FIRST_FILE=1          # 1s después de tx_in_progress (solo primer archivo)
GRACE_PERIOD_AFTER_TX_START=8      # 8s después de tx_start (inicio de archivo)
GRACE_AFTER_RESTART=2              # 2s después de reiniciar proceso RX
SHUTDOWN_AFTER_LAST_FILE=true      # Cerrar automáticamente después del último archivo

# Variables globales
RESTART_COUNT=0

# Directorio temporal para estado
STATE_DIR="/tmp/rx_manager_$$"
mkdir -p "$STATE_DIR"
STATE_FILE="$STATE_DIR/state"

# Exportar para que los procesos background puedan acceder
export STATE_FILE
export STATE_DIR

# Inicializar archivo de estado
echo "MANAGER_RUNNING=1" > "$STATE_FILE"
echo "TX_ACTIVE=0" >> "$STATE_FILE"
echo "TX_START_TIMESTAMP=" >> "$STATE_FILE"
echo "TX_COMPLETE_TIMESTAMP=" >> "$STATE_FILE"
echo "TX_COMPLETE_RECEIVED=0" >> "$STATE_FILE"
echo "RESTARTING=0" >> "$STATE_FILE"
echo "RX_PID=" >> "$STATE_FILE"
echo "RX_START_TIME=" >> "$STATE_FILE"
echo "CURRENT_FILENAME=" >> "$STATE_FILE"
echo "CURRENT_FILE_PROCESS_COUNT=0" >> "$STATE_FILE"
echo "TX_FILE_BYTES=0" >> "$STATE_FILE"
echo "IS_LAST_FILE=false" >> "$STATE_FILE"
echo "DESYNC_COUNT=0" >> "$STATE_FILE"
echo "FIRST_FILE_COMPLETED=false" >> "$STATE_FILE"
echo "TX_START_TIME=" >> "$STATE_FILE"
echo "BLOCKS_LOG_START_LINE=0" >> "$STATE_FILE"
echo "GRACE_PERIOD_SHOWN=0" >> "$STATE_FILE"
echo "ACK_RECEIVED=0" >> "$STATE_FILE"
echo "RESTART_TIME=" >> "$STATE_FILE"
echo "GRACE_COUNTDOWN_SHOWN=0" >> "$STATE_FILE"  # ✅ NUEVO

# ==================== FUNCIONES DE ESTADO ====================
get_state() {
    local key="$1"
    local default="${2:-}"
    grep "^$key=" "$STATE_FILE" 2>/dev/null | cut -d'=' -f2- || echo "$default"
}

set_state() {
    local key="$1"
    local value="$2"
    
    if grep -q "^$key=" "$STATE_FILE" 2>/dev/null; then
        sed -i "s|^$key=.*|$key=$value|" "$STATE_FILE"
    else
        echo "$key=$value" >> "$STATE_FILE"
    fi
}

# ==================== LOGGING ====================
log() {
    local message="$1"
    local level="${2:-INFO}"
    echo "[$(date '+%Y-%m-%d %H:%M:%S.%3N')] [$level] $message" | tee -a "$RX_LOG_FILE"
}

log_with_context() {
    local message="$1"
    local level="${2:-INFO}"
    local context="${3:-}"
    
    if [[ -n "$context" ]]; then
        echo "[$(date '+%Y-%m-%d %H:%M:%S.%3N')] [$level] [$context] $message" | tee -a "$RX_LOG_FILE"
    else
        log "$message" "$level"
    fi
}

# ==================== GESTIÓN DE PROCESOS RX ====================
start_rx_process() {
    log "Iniciando proceso RX..."
    
    # Actualizar contador de procesos para el archivo actual
    local current_count=$(get_state "CURRENT_FILE_PROCESS_COUNT" "0")
    local new_count=$((current_count + 1))
    set_state "CURRENT_FILE_PROCESS_COUNT" "$new_count"
    
    local filename=$(get_state "CURRENT_FILENAME" "UNKNOWN")
    
    # Registrar en historial de reinicios
    local reason="Inicio normal"
    if [[ $new_count -gt 1 ]]; then
        reason="Reinicio por desync detectado"
    fi
    
    echo "[$(date '+%Y-%m-%d %H:%M:%S')] PROCESS #${new_count} | File: ${filename} | Reason: ${reason}" >> "$RESTART_LOG"
    
    log "   Archivo: $filename"
    log "   Proceso #${new_count} para este archivo"
    
    # Ejecutar GNU Radio en background
    python3 "$RX_SCRIPT" > /dev/null 2>&1 &
    RX_PID=$!
    set_state "RX_PID" "$RX_PID"
    
    RX_START_TIME=$(date +%s)
    set_state "RX_START_TIME" "$RX_START_TIME"
    
    # ✅ NUEVO: Registrar tiempo de reinicio si es un reinicio
    if [[ $new_count -gt 1 ]]; then
        set_state "RESTART_TIME" "$RX_START_TIME"
        set_state "GRACE_COUNTDOWN_SHOWN" "0"  # ✅ Reset countdown flag
        log "   ⏰ Grace period de reinicio: ${GRACE_AFTER_RESTART}s"
    fi
    
    log "✅ Proceso RX iniciado (PID: $RX_PID)"
    
    # Esperar un momento para verificar que el proceso inició correctamente
    sleep 2
    
    if ! kill -0 "$RX_PID" 2>/dev/null; then
        log "⚠️  ADVERTENCIA: El proceso RX terminó inmediatamente" "WARNING"
        log "   Esto puede indicar un problema con el script: $RX_SCRIPT" "WARNING"
        log "   Verifique que el archivo existe y es ejecutable" "WARNING"
    else
        log "   Proceso RX verificado y corriendo correctamente"
    fi
    
    ((RESTART_COUNT++))
}

stop_rx_process() {
    local pid=$(get_state "RX_PID" "")
    
    if [[ -z "$pid" ]]; then
        log "No hay proceso RX activo para detener"
        return
    fi
    
    if ! kill -0 "$pid" 2>/dev/null; then
        log "Proceso RX (PID: $pid) ya no existe"
        set_state "RX_PID" ""
        return
    fi
    
    log "Deteniendo proceso RX (PID: $pid)..."
    kill -TERM "$pid" 2>/dev/null
    
    # Esperar hasta 2 segundos para terminación limpia
    local timeout=2
    while [[ $timeout -gt 0 ]] && kill -0 "$pid" 2>/dev/null; do
        sleep 0.5
        ((timeout--))
    done
    
    # Si aún está corriendo, forzar
    if kill -0 "$pid" 2>/dev/null; then
        log "   Forzando con SIGKILL..."
        kill -9 "$pid" 2>/dev/null
        sleep 0.5
    fi
    
    log "   ✓ Proceso detenido"
    set_state "RX_PID" ""
}

restart_rx_process() {
    local reason="$1"
    
    # ✅ CRÍTICO: No reiniciar si ya recibimos ACK
    local ack_received=$(get_state "ACK_RECEIVED" "0")
    if [[ $ack_received -eq 1 ]]; then
        log_with_context "⛔ ACK ya recibido, ignorando solicitud de reinicio" "INFO" "sync"
        return
    fi
    
    # Incrementar contador de desyncs
    local desync_count=$(get_state "DESYNC_COUNT" "0")
    ((desync_count++))
    set_state "DESYNC_COUNT" "$desync_count"
    
    log "╔══════════════════════════════════════════════════════════╗"
    log "🔄 REINICIANDO PROCESO RX"
    log "╚══════════════════════════════════════════════════════════╝"
    log "Razón: $reason"
    log "📊 Total de reinicios en esta sesión: $desync_count"
    log "════════════════════════════════════════════════════════"
    
    set_state "RESTARTING" "1"
    
    stop_rx_process
    sleep 2
    start_rx_process
    
    set_state "RESTARTING" "0"
}

# ==================== VERIFICACIÓN DE SINCRONIZACIÓN ====================
check_sync() {
    # ✅ STEP 0: CRÍTICO - Verificar si ya recibimos ACK
    local ack_received=$(get_state "ACK_RECEIVED" "0")
    if [[ $ack_received -eq 1 ]]; then
        log_with_context "⛔ ACK recibido, desactivando análisis de sync" "DEBUG" "sync"
        return 1  # No reiniciar
    fi
    
    # ✅ STEP 1: Verificar grace period
    local now=$(date +%s)
    local grace_active=false
    local grace_type=""
    local grace_remaining=0
    local grace_priority=0  # 0=ninguno, 1=tx_start, 2=restart (mayor prioridad)
    
    # ✅ Grace 1: Después de tx_start (inicio de archivo)
    local tx_start_time=$(get_state "TX_START_TIME" "0")
    if [[ -n "$tx_start_time" && "$tx_start_time" != "0" ]]; then
        local elapsed_since_start=$((now - tx_start_time))
        
        # Determinar grace period según si es primer archivo o subsiguiente
        local first_completed=$(get_state "FIRST_FILE_COMPLETED" "false")
        local grace_period=$GRACE_PERIOD_AFTER_TX_START
        
        if [[ "$first_completed" == "false" ]]; then
            grace_period=$GRACE_PERIOD_FIRST_FILE
            grace_type="tx_in_progress (primer archivo)"
        else
            grace_type="tx_start"
        fi
        
        if [[ $elapsed_since_start -lt $grace_period ]]; then
            grace_active=true
            grace_remaining=$((grace_period - elapsed_since_start))
            grace_priority=1
        fi
    fi
    
    # ✅ Grace 2: Después de reinicio (PRIORIDAD MAYOR - sobrescribe grace 1)
    local restart_time=$(get_state "RESTART_TIME" "0")
    if [[ -n "$restart_time" && "$restart_time" != "0" ]]; then
        local elapsed_since_restart=$((now - restart_time))
        
        if [[ $elapsed_since_restart -lt $GRACE_AFTER_RESTART ]]; then
            # Grace de reinicio tiene prioridad sobre tx_start
            grace_active=true
            grace_remaining=$((GRACE_AFTER_RESTART - elapsed_since_restart))
            grace_type="reinicio de proceso RX"
            grace_priority=2
        fi
    fi
    
    # ✅ NUEVO: Si hay grace period activo, mostrar cuenta regresiva visible
    if [[ "$grace_active" == "true" ]]; then
        # Mostrar barra de progreso visual
        local bar_length=20
        local progress=$((($grace_remaining * 100) / ${GRACE_AFTER_RESTART:-2}))
        local filled=$((progress * bar_length / 100))
        local empty=$((bar_length - filled))
        
        local bar="["
        for ((i=0; i<filled; i++)); do bar+="█"; done
        for ((i=0; i<empty; i++)); do bar+="░"; done
        bar+="]"
        
        log_with_context "⏳ Grace: ${grace_remaining}s ${bar} (${grace_type})" "INFO" "sync"
        return 1
    fi
    
    # Marcar que el grace period completó (solo una vez)
    local grace_shown=$(get_state "GRACE_PERIOD_SHOWN" "0")
    if [[ "$grace_shown" == "0" ]]; then
        log_with_context "✅ Grace period completado, análisis activado" "INFO" "sync"
        set_state "GRACE_PERIOD_SHOWN" "1"
        
        # Limpiar restart_time para evitar verificaciones futuras
        set_state "RESTART_TIME" "0"
    fi
    
    # ✅ STEP 2: Verificar que existe el archivo de bloques
    if [[ ! -f "$BLOQUES_LOG_FILE" ]]; then
        log_with_context "Archivo de bloques no existe aún" "DEBUG" "sync"
        return 1
    fi
    
    # ✅ STEP 3: Obtener bloques desde el inicio del archivo actual
    local start_line=$(get_state "BLOCKS_LOG_START_LINE" "0")
    local total_blocks=$(wc -l < "$BLOQUES_LOG_FILE" 2>/dev/null || echo 0)
    local blocks_since_start=$((total_blocks - start_line))
    
    # ✅ STEP 4: Verificar que hay suficientes bloques en la ventana
    if [[ $blocks_since_start -eq 0 ]]; then
        log_with_context "No hay bloques para analizar aún" "DEBUG" "sync"
        return 1
    fi
    
    # ✅ STEP 5: Determinar tamaño de ventana (hasta 100 bloques)
    local window_blocks=$SLIDING_WINDOW_SIZE
    if [[ $blocks_since_start -lt $window_blocks ]]; then
        window_blocks=$blocks_since_start
    fi
    
    # ✅ STEP 6: Obtener los últimos N bloques de la ventana
    local recent_content=$(tail -n "$window_blocks" "$BLOQUES_LOG_FILE")
    
    # ✅ STEP 7: Contar bloques GOOD y BAD
    local good_count=$(echo "$recent_content" | grep -c 'Bloque correcto' 2>/dev/null || echo 0)
    good_count=${good_count//[^0-9]/}
    good_count=${good_count:-0}
    
    local bad_count=$(echo "$recent_content" | grep -c 'Bloque incorrecto' 2>/dev/null || echo 0)
    bad_count=${bad_count//[^0-9]/}
    bad_count=${bad_count:-0}
    
    local total=$((good_count + bad_count))
    
    if [[ $total -eq 0 ]]; then
        log_with_context "No hay datos válidos en la ventana" "DEBUG" "sync"
        return 1
    fi
    
    # ✅ STEP 8: Calcular bloques consecutivos BAD (dentro de la ventana)
    local consecutive_bad=0
    local max_consecutive_bad=0
    
    while IFS= read -r line; do
        if echo "$line" | grep -q 'Bloque incorrecto'; then
            ((consecutive_bad++))
            if [[ $consecutive_bad -gt $max_consecutive_bad ]]; then
                max_consecutive_bad=$consecutive_bad
            fi
        else
            consecutive_bad=0
        fi
    done <<< "$recent_content"
    
    local bad_percentage=$((bad_count * 100 / total))
    
    # ✅ STEP 9: Logs detallados
    log_with_context "════════════════════════════════════════════════════════════" "DEBUG" "sync"
    log_with_context "Verificación de sincronización (ventana deslizante)" "DEBUG" "sync"
    log_with_context "   Ventana: últimos $window_blocks bloques (de $blocks_since_start totales)" "DEBUG" "sync"
    log_with_context "   Correctos (GOOD): $good_count | Incorrectos (BAD): $bad_count" "DEBUG" "sync"
    log_with_context "   Tasa de error: $bad_percentage%" "DEBUG" "sync"
    log_with_context "   Bloques consecutivos BAD (máx): $max_consecutive_bad" "DEBUG" "sync"
    
    # ✅ STEP 10: Decisión de reinicio
    if [[ $max_consecutive_bad -ge $CONSECUTIVE_BAD_THRESHOLD ]]; then
        log_with_context "⚠️  DESYNC DETECTADO: $max_consecutive_bad bloques consecutivos BAD (>= $CONSECUTIVE_BAD_THRESHOLD)" "WARNING" "sync"
        log_with_context "════════════════════════════════════════════════════════════" "DEBUG" "sync"
        return 0  # Señal para reiniciar
    else
        log_with_context "✅ Sincronización OK ($((100 - bad_percentage))% correctos, máx $max_consecutive_bad consecutivos BAD)" "DEBUG" "sync"
        log_with_context "════════════════════════════════════════════════════════════" "DEBUG" "sync"
    fi
    
    return 1  # No reiniciar
}

# ==================== LISTENER DE tx_in_progress (PUERTO 47003) ====================
progress_listener() {
    log_with_context "Iniciando listener de tx_in_progress en puerto $PROGRESS_PORT" "INFO" "progress"
    
    while true; do
        local manager_state=$(get_state "MANAGER_RUNNING" "1")
        if [[ "$manager_state" -eq 0 ]]; then
            log_with_context "Saliendo: MANAGER_RUNNING=0" "DEBUG" "progress"
            break
        fi
        
        # Solo escuchar si aún no completamos el primer archivo
        local first_completed=$(get_state "FIRST_FILE_COMPLETED" "false")
        if [[ "$first_completed" == "true" ]]; then
            sleep 1
            continue
        fi
        
        local message=$(timeout 2 nc -u -l -p "$PROGRESS_PORT" 2>/dev/null)
        
        if [[ -n "$message" ]]; then
            if echo "$message" | grep -q '"event":"tx_in_progress"'; then
                local tx_count=$(echo "$message" | grep -o '"tx_count":[0-9]*' | cut -d':' -f2)
                
                log_with_context "📨 tx_in_progress #$tx_count recibido" "INFO" "progress"
                
                local tx_active=$(get_state "TX_ACTIVE" "0")
                if [[ $tx_active -eq 0 ]]; then
                    log_with_context "   ⚠️  RX iniciado después del TX - Activando verificación" "WARNING" "progress"
                    set_state "TX_ACTIVE" "1"
                    
                    local now=$(date +%s)
                    set_state "TX_START_TIME" "$now"
                    set_state "GRACE_PERIOD_SHOWN" "0"
                    
                    local file_size=$(echo "$message" | grep -o '"file_size":[0-9]*' | cut -d':' -f2)
                    if [[ -n "$file_size" ]]; then
                        set_state "TX_FILE_BYTES" "$file_size"
                    fi
                fi
            fi
        fi
    done
    
    log_with_context "Listener de tx_in_progress finalizado" "INFO" "progress"
}

# ==================== LISTENER DE NOTIFICACIONES (PUERTO 47001) ====================
notification_listener() {
    log_with_context "Iniciando listener de notificaciones UDP en puerto $NOTIFY_PORT" "INFO" "listener"
    
    local check_count=0
    
    while true; do
        local manager_state=$(get_state "MANAGER_RUNNING" "1")
        if [[ "$manager_state" -eq 0 ]]; then
            log_with_context "Saliendo: MANAGER_RUNNING=0 (check #$check_count)" "DEBUG" "listener"
            break
        fi
        
        ((check_count++))
        
        local message=$(timeout 2 nc -u -l -p "$NOTIFY_PORT" 2>/dev/null)
        
        if [[ -n "$message" ]]; then
            log_with_context "📨 Mensaje UDP recibido (check #$check_count)" "DEBUG" "listener"
            
            if echo "$message" | grep -q '"event":"tx_start"'; then
                local filename=$(echo "$message" | grep -o '"filename":"[^"]*"' | cut -d'"' -f4)
                local file_bytes=$(echo "$message" | grep -o '"bytes":[0-9]*' | cut -d':' -f2)
                local attempt=$(echo "$message" | grep -o '"attempt":[0-9]*' | cut -d':' -f2)
                local is_last=$(echo "$message" | grep -o '"is_last":[a-z]*' | cut -d':' -f2)
                
                log_with_context "📨 tx_start recibido" "INFO" "listener"
                log_with_context "   Archivo: ${filename:-N/A} (${file_bytes:-N/A} bytes)" "INFO" "listener"
                log_with_context "   Intento: ${attempt:-N/A}, Último: ${is_last:-N/A}" "INFO" "listener"
                
                # ✅ Resetear flags al iniciar nueva transmisión
                set_state "ACK_RECEIVED" "0"
                set_state "RESTART_TIME" "0"  # Limpiar restart time
                
                set_state "TX_ACTIVE" "1"
                set_state "CURRENT_FILENAME" "$filename"
                set_state "TX_FILE_BYTES" "$file_bytes"
                set_state "IS_LAST_FILE" "$is_last"
                
                # Marcar tiempo de inicio para grace period
                local now=$(date +%s)
                set_state "TX_START_TIME" "$now"
                set_state "GRACE_PERIOD_SHOWN" "0"
                
                if [[ "$attempt" == "1" ]]; then
                    set_state "CURRENT_FILE_PROCESS_COUNT" "0"
                    local current_lines=$(wc -l < "$BLOQUES_LOG_FILE" 2>/dev/null || echo 0)
                    set_state "BLOCKS_LOG_START_LINE" "$current_lines"
                    log_with_context "   📊 Nuevo archivo - Línea de inicio: $current_lines" "INFO" "listener"
                else
                    local current_lines=$(wc -l < "$BLOQUES_LOG_FILE" 2>/dev/null || echo 0)
                    set_state "BLOCKS_LOG_START_LINE" "$current_lines"
                    log_with_context "   🔄 Reintento #$attempt - Línea de inicio: $current_lines" "INFO" "listener"
                fi
            
            elif echo "$message" | grep -q '"event":"tx_complete"'; then
                local filename=$(echo "$message" | grep -o '"filename":"[^"]*"' | cut -d'"' -f4)
                
                log_with_context "📨 tx_complete recibido: ${filename:-N/A}" "INFO" "listener"
                set_state "TX_COMPLETE_RECEIVED" "1"
                
                local is_last=$(get_state "IS_LAST_FILE" "false")
                if [[ "$is_last" == "true" ]] && [[ "$SHUTDOWN_AFTER_LAST_FILE" == "true" ]]; then
                    log_with_context "🏁 Último archivo completado, cerrando RX Manager..." "INFO" "listener"
                    set_state "MANAGER_RUNNING" "0"
                    break
                fi
            
            elif echo "$message" | grep -q '"event":"rx_ack_sent"'; then
                local filename=$(echo "$message" | grep -o '"filename":"[^"]*"' | cut -d'"' -f4)
                local bytes=$(echo "$message" | grep -o '"bytes":[0-9]*' | cut -d':' -f2)
                local transmisiones=$(echo "$message" | grep -o '"transmisiones":[0-9]*' | cut -d':' -f2)
                
                log_with_context "📨 rx_ack_sent recibido del Parser" "INFO" "listener"
                log_with_context "   Bytes: ${bytes:-N/A}, Transmisiones: ${transmisiones:-N/A}" "INFO" "listener"
                
                # ✅ CRÍTICO: Activar flag inmediatamente para detener sync monitor
                set_state "ACK_RECEIVED" "1"
                log_with_context "   🛑 Flag ACK_RECEIVED activado - Sync monitor desactivado" "INFO" "listener"
                
                # ✅ NUEVO: Reenviar ACK al TX Manager (actuar como puente)
                log_with_context "   🔄 Reenviando ACK al TX Manager (puerto $ACK_PORT)..." "INFO" "listener"
                
                # Construir mensaje ACK para TX Manager
                local timestamp=$(date -Iseconds)
                local tx_ack_msg="{\"status\":\"complete\",\"timestamp\":\"$timestamp\",\"bytes\":${bytes:-0},\"transmisiones\":${transmisiones:-10}}"
                
                # Reenviar al TX Manager
                echo "$tx_ack_msg" | nc -u -w1 "$TX_IP" "$ACK_PORT" 2>/dev/null
                
                if [[ $? -eq 0 ]]; then
                    log_with_context "   ✅ ACK reenviado exitosamente al TX Manager" "INFO" "listener"
                else
                    log_with_context "   ⚠️  Error al reenviar ACK al TX Manager" "WARNING" "listener"
                fi
                
                # Marcar primer archivo completado
                local first_completed=$(get_state "FIRST_FILE_COMPLETED" "false")
                if [[ "$first_completed" == "false" ]]; then
                    set_state "FIRST_FILE_COMPLETED" "true"
                    log_with_context "   🎯 PRIMER ARCHIVO COMPLETADO" "INFO" "listener"
                fi
                
                log_with_context "   ✅ Deteniendo verificación de sincronización" "INFO" "listener"
                set_state "TX_ACTIVE" "0"
                set_state "TX_COMPLETE_RECEIVED" "0"
                
                local is_last=$(get_state "IS_LAST_FILE" "false")
                if [[ "$is_last" == "true" ]]; then
                    log_with_context "🏁 ÚLTIMO ARCHIVO - Cerrando RX Manager..." "INFO" "listener"
                    
                    local restart_count=$(get_state "DESYNC_COUNT" "0")
                    log_with_context "📊 Total de reinicios: $restart_count" "INFO" "listener"
                    
                    # Dar tiempo para que sync monitor vea el ACK_RECEIVED flag
                    sleep 2
                    
                    stop_rx_process
                    set_state "MANAGER_RUNNING" "0"
                    break
                fi
            fi
        fi
    done
    
    log_with_context "Listener de notificaciones finalizado" "INFO" "listener"
}

# ==================== MONITOR DE SINCRONIZACIÓN ====================
sync_monitor() {
    log_with_context "Iniciando monitor de sincronización" "INFO" "monitor"
    log_with_context "   Intervalo: ${SYNC_CHECK_INTERVAL}s" "INFO" "monitor"
    log_with_context "   Ventana deslizante: $SLIDING_WINDOW_SIZE bloques" "INFO" "monitor"
    log_with_context "   Threshold consecutivos BAD: $CONSECUTIVE_BAD_THRESHOLD" "INFO" "monitor"
    log_with_context "   Grace primer archivo: ${GRACE_PERIOD_FIRST_FILE}s" "INFO" "monitor"
    log_with_context "   Grace inicio de archivo: ${GRACE_PERIOD_AFTER_TX_START}s" "INFO" "monitor"
    log_with_context "   Grace después de reinicio: ${GRACE_AFTER_RESTART}s" "INFO" "monitor"
    
    local check_count=0
    
    while true; do
        # Verificar si el manager sigue corriendo
        if [[ ! -f "$STATE_FILE" ]]; then
            log_with_context "Saliendo: STATE_FILE no existe" "DEBUG" "monitor"
            break
        fi
        
        local manager_state=$(get_state "MANAGER_RUNNING" "0")
        if [[ "$manager_state" -eq 0 ]]; then
            log_with_context "Saliendo: MANAGER_RUNNING=0" "DEBUG" "monitor"
            break
        fi
        
        sleep $SYNC_CHECK_INTERVAL
        ((check_count++))
        
        # ✅ CRÍTICO: Verificar flag de ACK ANTES de cualquier análisis
        local ack_received=$(get_state "ACK_RECEIVED" "0")
        if [[ $ack_received -eq 1 ]]; then
            log_with_context "Verificación #$check_count - ACK recibido, monitor desactivado" "DEBUG" "monitor"
            continue
        fi
        
        local restarting=$(get_state "RESTARTING" "0")
        if [[ $restarting -eq 1 ]]; then
            log_with_context "Reinicio en progreso, saltando verificación" "DEBUG" "monitor"
            continue
        fi
        
        local tx_active=$(get_state "TX_ACTIVE" "0")
        
        if [[ $tx_active -eq 1 ]]; then
            log_with_context "Verificación #$check_count - TX activo" "DEBUG" "monitor"
            
            if check_sync; then
                log_with_context "⚠️  Desync detectado, iniciando reinicio..." "WARNING" "monitor"
                restart_rx_process "Pérdida de sincronización - $CONSECUTIVE_BAD_THRESHOLD+ bloques consecutivos BAD"
            fi
        else
            log_with_context "Verificación #$check_count - TX inactivo (esperando)" "DEBUG" "monitor"
        fi
    done
    
    log_with_context "Monitor de sincronización finalizado" "INFO" "monitor"
}

# ==================== CLEANUP ====================
cleanup() {
    log ""
    log "⚠️  Señal de interrupción recibida"
    log "Deteniendo RX Manager..."
    
    set_state "MANAGER_RUNNING" "0"
    sleep 2
    
    stop_rx_process
    rm -rf "$STATE_DIR"
    
    log "RX Manager finalizado"
    log "════════════════════════════════════════════════════════"
    
    exit 0
}

# ==================== MAIN ====================
main() {
    trap cleanup SIGINT SIGTERM
    
    # Limpiar log del RX Manager al inicio
    > "$RX_LOG_FILE"
    
    log "════════════════════════════════════════════════════════"
    log "RX MANAGER v4.4 INICIADO (CON CUENTA REGRESIVA)"
    log "════════════════════════════════════════════════════════"
    log "Script RX: $RX_SCRIPT"
    log "Log de bloques: $BLOQUES_LOG_FILE"
    log "════════════════════════════════════════════════════════"
    log ""
    log "✅ PUERTOS:"
    log "   • tx_in_progress (primer archivo): $PROGRESS_PORT"
    log "   • tx_start/tx_complete/rx_ack_sent: $NOTIFY_PORT"
    log "   • Reenvío ACK al TX Manager: $ACK_PORT"
    log ""
    log "✅ CONFIGURACIÓN:"
    log "   • Ventana deslizante: $SLIDING_WINDOW_SIZE bloques"
    log "   • Threshold consecutivos BAD: $CONSECUTIVE_BAD_THRESHOLD"
    log "   • Intervalo de verificación: ${SYNC_CHECK_INTERVAL}s"
    log ""
    log "✅ GRACE PERIODS (SIMPLIFICADOS):"
    log "   • Primer archivo (tx_in_progress): ${GRACE_PERIOD_FIRST_FILE}s"
    log "   • Inicio de archivo (tx_start):    ${GRACE_PERIOD_AFTER_TX_START}s"
    log "   • Después de reinicio:             ${GRACE_AFTER_RESTART}s ⭐ PRIORIDAD"
    log ""
    log "✅ MEJORAS v4.4:"
    log "   • ⏳ Cuenta regresiva VISIBLE durante grace periods"
    log "   • 🎯 Grace de reinicio tiene PRIORIDAD sobre tx_start"
    log "   • 📊 Barra de progreso visual para mejor UX"
    log "   • ✅ Mejor aislamiento de bloques entre reinicios"
    log ""
    
    # Verificar netcat
    if ! command -v nc &> /dev/null; then
        log "❌ Error: 'nc' (netcat) no está instalado" "ERROR"
        exit 1
    fi
    
    # Limpiar log de bloques
    > "$BLOQUES_LOG_FILE"
    log "Log de bloques inicializado"
    
    # Iniciar proceso RX
    start_rx_process
    
    # Iniciar listener de tx_in_progress en background (puerto 47003)
    progress_listener &
    local progress_pid=$!
    log "Listener de tx_in_progress iniciado (PID: $progress_pid)"
    
    # Iniciar listener de notificaciones en background (puerto 47001)
    notification_listener &
    local listener_pid=$!
    log "Listener de notificaciones iniciado (PID: $listener_pid)"
    
    # Iniciar monitor de sincronización en background
    sync_monitor &
    local monitor_pid=$!
    log "Monitor de sincronización iniciado (PID: $monitor_pid)"
    
    # Esperar a que terminen los procesos en background
    wait $progress_pid $listener_pid $monitor_pid
    
    log ""
    log "Todos los procesos han finalizado"
    cleanup
}

# Ejecutar main
main "$@"
