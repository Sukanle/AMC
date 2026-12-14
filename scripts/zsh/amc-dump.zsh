#compdef amc-dump
# zsh completion for amc-dump: the program answers (`amc-dump __complete <words>`).
_amc_dump_complete() {
    local -a out values
    local line directive
    out=("${(@f)$("amc-dump" __complete "${(@)words[2,CURRENT]}" 2>/dev/null)}")
    directive="${out[-1]#:}"
    out=("${(@)out[1,-2]}")
    for line in "${out[@]}"; do values+=("${line//:/\\:}"); done
    values=("${(@)values//$'\t'/:}")
    if (( ${#values} )); then
        _describe -t values 'amc-dump' values
    elif [[ "$directive" == 1 ]]; then
        _files
    elif [[ "$directive" == 2 ]]; then
        _files -/
    fi
}
compdef _amc_dump_complete amc-dump
