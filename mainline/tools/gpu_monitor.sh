#!/usr/bin/env bash
# ============================================================
#  gpu_monitor.sh —— GPU 持续监测脚本（中文界面）
#
#  适用环境：MediaTek MT6789 + Mali-G57 (Panfrost) / Ubuntu aarch64
#  数据来源：
#    GPU 占用率  Panfrost gpu_time_ns 的忙碌时间占比（非着色器饱和度）
#    GPU 频率    Panfrost devfreq 的 cur_freq（Hz），兼容 5.10 GED（kHz）
#    GPU 温度    按 thermal_zone 的 gpu1、gpu2 类型查找
#
#  用法：
#    ./gpu_monitor.sh                 # 每 2 秒采样一次，一直运行
#    ./gpu_monitor.sh -i 1            # 每 1 秒采样一次
#    ./gpu_monitor.sh -n 60           # 采样 60 次后自动停止
#    ./gpu_monitor.sh -l gpu.csv      # 同时把数据写入 CSV 日志
#    ./gpu_monitor.sh -i 2 -n 10      # 采样十次
#    ./gpu_monitor.sh -h              # 查看帮助
# ============================================================
set -u
export LC_NUMERIC=C

UTIL_FILE=""
FREQ_FILE=""
TEMP1_FILE=""
TEMP2_FILE=""
for dev in /sys/class/drm/renderD*/device; do
    [[ -e "$dev/driver" && "$(basename "$(readlink -f "$dev/driver")")" == panfrost ]] || continue
    [[ ! -r "$dev/gpu_time_ns" ]] || UTIL_FILE="$dev/gpu_time_ns"
    for f in "$dev"/devfreq/*/cur_freq; do
        if [[ -r "$f" ]]; then FREQ_FILE="$f"; break; fi
    done
    break
done
[[ -n "$FREQ_FILE" ]] || FREQ_FILE=/sys/kernel/ged/hal/current_freqency
for f in /sys/class/thermal/thermal_zone*/type; do
    [[ -r "$f" ]] && read -r sensor <"$f" || continue
    case "$sensor" in
        gpu1) TEMP1_FILE="${f%/*}/temp" ;;
        gpu2) TEMP2_FILE="${f%/*}/temp" ;;
    esac
done

INTERVAL=2
COUNT=0          # 0 表示不限次数
LOG_FILE=""
LAST_ERR=""          # 最近一次读取失败的系统报错

# ---------- 中文帮助 ----------
show_help() {
    cat <<'EOF'
用法：gpu_monitor.sh [选项]

选项：
  -i, --interval <秒>   采样间隔，默认 2 秒
  -n, --count <次数>    采样指定次数后自动停止，默认 0（一直运行）
  -l, --log <文件>      将采样数据追加写入 CSV 文件（含中文表头）
  -h, --help            显示本帮助

示例：
  ./gpu_monitor.sh
  ./gpu_monitor.sh -i 1 -n 60
  ./gpu_monitor.sh -l gpu_log.csv

说明：
  1. 按 Panfrost 任务槽忙碌时间计算，第一行需等待一个采样间隔。
     老驱动只显示任务中断增量，不能据此换算成占用百分比。
  2. 按 Ctrl+C 可随时停止，并输出本次统计结果。
EOF
}

read_value() {
    [[ -r $1 ]] && cat "$1" 2>/dev/null
}

# 把字段转成非负整数（去掉小数点及之后的内容），非法则返回空
to_int() {
    local s="$1"
    s="${s%%.*}"
    case "$s" in
        ''|*[!0-9]*) printf '' ;;
        *)           printf '%s' "$s" ;;
    esac
}

# 重复输出字符：repeat_char <次数> <字符>
repeat_char() {
    local n="$1" ch="$2" s="" i
    for ((i = 0; i < n; i++)); do s+="$ch"; done
    printf '%s' "$s"
}

# ---------- 参数解析 ----------
while [ $# -gt 0 ]; do
    case "$1" in
        -i|--interval|-n|--count|-l|--log)
            if (( $# < 2 )); then printf '缺少参数 %s 的值\n' "$1" >&2; exit 2; fi ;;
    esac
    case "$1" in
        -i|--interval) INTERVAL="${2:-2}"; shift 2 ;;
        -n|--count)    COUNT="${2:-0}"; shift 2 ;;
        -l|--log)      LOG_FILE="${2:-}"; shift 2 ;;
        -h|--help)     show_help; exit 0 ;;
        *) echo "未知选项：$1（使用 -h 查看帮助）"; exit 1 ;;
    esac
done

# 校验参数
case "$INTERVAL" in
    ''|*[!0-9]*) echo "错误：采样间隔必须是正整数（秒）"; exit 1 ;;
esac
[ "$INTERVAL" -lt 1 ] && INTERVAL=1
case "$COUNT" in
    ''|*[!0-9]*) echo "错误：采样次数必须是非负整数"; exit 1 ;;
esac

# ---------- 界面辅助 ----------
if [ -t 1 ]; then
    IS_TTY=1
    RED=$'\033[31m'; YELLOW=$'\033[33m'; GREEN=$'\033[32m'
    BOLD=$'\033[1m'; GRAY=$'\033[90m'; RESET=$'\033[0m'
else
    IS_TTY=0
    RED=""; YELLOW=""; GREEN=""; BOLD=""; GRAY=""; RESET=""
fi

WIDTH=72
if [ "$IS_TTY" -eq 1 ] && command -v tput >/dev/null 2>&1; then
    cols=$(tput cols 2>/dev/null || echo 72)
    case "$cols" in ''|*[!0-9]*) cols=72 ;; esac
    [ "$cols" -ge 40 ] && WIDTH=$(( cols > 100 ? 100 : cols ))
fi
SEP=$(repeat_char "$WIDTH" '─')

# 统计变量
SAMPLES=0
UTIL_SUM=0; UTIL_N=0; UTIL_MAX=0
TEMP_SUM=0; TEMP_N=0; TEMP_MAX=0

cleanup() {
    [ "$IS_TTY" -eq 1 ] && printf '\033[?25h'   # 恢复光标
    printf '\n%s\n' "$SEP"
    if [ "$SAMPLES" -gt 0 ]; then
        printf '%s监测结束%s  样本数：%d\n' "$BOLD" "$RESET" "$SAMPLES"
        if [ "$UTIL_N" -gt 0 ]; then
            avg_u=$(awk -v s="$UTIL_SUM" -v n="$UTIL_N" 'BEGIN{printf "%.1f", s/n}')
            printf 'GPU 占用率：平均 %s%%  最高 %s%%\n' "$avg_u" "$UTIL_MAX"
        else
            printf 'GPU 占用率：本次未获取到（原因：%s）\n' "${LAST_ERR:-读取失败}"
        fi
        if [ "$TEMP_N" -gt 0 ]; then
            avg_t=$(awk -v s="$TEMP_SUM" -v n="$TEMP_N" 'BEGIN{printf "%.1f", s/n}')
            printf 'GPU 温度  ：平均 %s°C  最高 %s°C\n' "$avg_t" "$TEMP_MAX"
        fi
        [ -n "$LOG_FILE" ] && printf '日志已保存至：%s\n' "$LOG_FILE"
    else
        printf '已停止监测。\n'
    fi
    exit 0
}
trap cleanup INT TERM

read_irq() {
    awk '/panfrost-job/ {s=0;for(i=2;i<=NF && $i~/^[0-9]+$/;i++)s+=$i; printf "%.0f",s;exit}' /proc/interrupts 2>/dev/null
}
prev_b='' prev_i=''
sample_usage() {
    local b i extra db di
    UTIL_VAL=''
    if [[ -n $UTIL_FILE ]] && read -r b i extra < "$UTIL_FILE" && [[ $b =~ ^[0-9]+$ && $i =~ ^[0-9]+$ && -z $extra ]]; then
        if [[ -n $prev_b ]]; then
            db=$((b-prev_b)); di=$((i-prev_i))
            if (( db>=0 && di>=0 && db+di>0 )); then
                UTIL_VAL=$(awk -v b="$db" -v i="$di" 'BEGIN{printf "%.0f",100*b/(b+i)}')
            fi
        fi
        prev_b=$b; prev_i=$i
    else
        prev_b=''; prev_i=''
    fi
    return 0
}
# ---------- 启动信息 ----------
echo "$SEP"
printf '%sGPU 持续监测（按 Ctrl+C 停止）%s\n' "$BOLD" "$RESET"
if [ "$COUNT" -eq 0 ]; then
    printf '采样间隔：%d 秒   采样次数：不限\n' "$INTERVAL"
else
    printf '采样间隔：%d 秒   采样次数：%d\n' "$INTERVAL" "$COUNT"
fi
if [[ -n $UTIL_FILE ]]; then
    printf '忙碌时间来源：%s\n' "$UTIL_FILE"
else
    LAST_ERR='当前驱动未提供可读的 gpu_time_ns，任务中断数不是占用率'
    printf '%s\n' "$LAST_ERR"
fi
sample_usage
prev_irq=$(read_irq)
echo "$SEP"
printf '%s %-19s %s%s\n' "时间" "占用率（进度条）        " "频率" "       温度"
echo "$SEP"

# 日志文件：不存在则写入中文表头
if [ -n "$LOG_FILE" ]; then
    if [ ! -s "$LOG_FILE" ]; then
        printf '时间,GPU占用率(%%),GPU频率(MHz),GPU1温度(°C),GPU2温度(°C)\n' > "$LOG_FILE" || {
            echo "错误：无法写入日志文件：$LOG_FILE"
            exit 1
        }
    fi
fi

# 隐藏光标
[ "$IS_TTY" -eq 1 ] && printf '\033[?25l'

# ---------- 主循环 ----------
while :; do
    sleep "$INTERVAL"
    NOW=$(date '+%Y-%m-%d %H:%M:%S')

    sample_usage
    irq=$(read_irq); irq_text=''
    if [[ $irq =~ ^[0-9]+$ && $prev_irq =~ ^[0-9]+$ ]] && (( irq >= prev_irq )); then
        irq_text="任务中断 +$((irq-prev_irq))"
    fi
    prev_irq=$irq
    UTIL_TEXT="不可用"; BAR=""
    if [ -n "$UTIL_VAL" ]; then
        [ "$UTIL_VAL" -gt 100 ] && UTIL_VAL=100
        UTIL_TEXT="${UTIL_VAL}%"
        filled=$(( UTIL_VAL * 20 / 100 ))
        empty=$(( 20 - filled ))
        BAR="$(repeat_char "$filled" '█')$(repeat_char "$empty" '░')"
        UTIL_SUM=$(( UTIL_SUM + UTIL_VAL )); UTIL_N=$(( UTIL_N + 1 ))
        [ "$UTIL_VAL" -gt "$UTIL_MAX" ] && UTIL_MAX=$UTIL_VAL
    fi

    # 2) GPU 频率（主线 devfreq 使用 Hz，旧版 GED 使用 kHz）
    FREQ_MHZ=""
    FREQ_TEXT="不可用"
    if RAW_FREQ=$(read_value "$FREQ_FILE"); then
        FREQ_TOK=$(to_int "$(awk '{print (NF>1?$2:$1);exit}' <<< "$RAW_FREQ")")
        if [ -n "$FREQ_TOK" ]; then
            if [[ $FREQ_FILE == */cur_freq ]]; then
                FREQ_MHZ=$(( (FREQ_TOK + 500000) / 1000000 ))
            elif [ "$FREQ_TOK" -ge 10000 ]; then
                FREQ_MHZ=$(( FREQ_TOK / 1000 ))
            else
                FREQ_MHZ=$FREQ_TOK
            fi
            FREQ_TEXT="${FREQ_MHZ} MHz"
            [ "$FREQ_MHZ" -eq 0 ] && FREQ_TEXT="0 MHz(休眠)"
        fi
    fi

    # 3) GPU 温度（毫摄氏度 -> 摄氏度）
    T1_RAW=""; T2_RAW=""
    [ -r "$TEMP1_FILE" ] && T1_RAW=$(cat "$TEMP1_FILE" 2>/dev/null)
    [ -r "$TEMP2_FILE" ] && T2_RAW=$(cat "$TEMP2_FILE" 2>/dev/null)
    T1_SHOW=""; T2_SHOW=""
    if [[ $T1_RAW =~ ^-?[0-9]+$ ]]; then
        T1_SHOW=$(awk -v t="$T1_RAW" 'BEGIN{printf "%.1f", t/1000}')
        TEMP_SUM=$(awk -v s="$TEMP_SUM" -v t="$T1_RAW" 'BEGIN{printf "%.1f", s + t/1000}')
        TEMP_N=$(( TEMP_N + 1 ))
        TEMP_MAX=$(awk -v a="$TEMP_MAX" -v b="$T1_SHOW" 'BEGIN{print (b>a)?b:a}')
    fi
    [[ $T2_RAW =~ ^-?[0-9]+$ ]] && T2_SHOW=$(awk -v t="$T2_RAW" 'BEGIN{printf "%.1f", t/1000}')
    if [ -n "$T1_SHOW" ] && [ -n "$T2_SHOW" ]; then
        TEMP_TEXT="${T1_SHOW}°C / ${T2_SHOW}°C"
    elif [ -n "$T1_SHOW" ]; then
        TEMP_TEXT="${T1_SHOW}°C"
    elif [ -n "$T2_SHOW" ]; then
        TEMP_TEXT="${T2_SHOW}°C"
    else
        TEMP_TEXT="—"
    fi

    # 4) 输出一行
    if [ -n "$UTIL_VAL" ]; then
        if [ "$UTIL_VAL" -ge 80 ]; then COLOR="$RED"
        elif [ "$UTIL_VAL" -ge 50 ]; then COLOR="$YELLOW"
        else COLOR="$GREEN"; fi
        printf '%s[%s]%s 占用 %s%3s%s %s  频率 %-12s 温度 %s\n' \
            "$GRAY" "$NOW" "$RESET" "$COLOR" "$UTIL_VAL%" "$RESET" "$BAR" "$FREQ_TEXT" "$TEMP_TEXT"
    else
        printf '%s[%s]%s 占用 %s%3s%s %s  频率 %-12s 温度 %s\n' \
            "$GRAY" "$NOW" "$RESET" "$YELLOW" "$UTIL_TEXT" "$RESET" "$irq_text" "$FREQ_TEXT" "$TEMP_TEXT"
    fi

    # 5) 写日志
    if [ -n "$LOG_FILE" ]; then
        printf '%s,%s,%s,%s,%s\n' "$NOW" "$UTIL_VAL" "$FREQ_MHZ" "$T1_SHOW" "$T2_SHOW" >> "$LOG_FILE"
    fi

    SAMPLES=$(( SAMPLES + 1 ))
    if [ "$COUNT" -gt 0 ] && [ "$SAMPLES" -ge "$COUNT" ]; then
        break
    fi
done

cleanup
