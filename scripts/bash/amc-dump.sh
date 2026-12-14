# bash completion for amc-dump: the program answers (`amc-dump __complete <words>`).
_amc_dump_complete() {
    local IFS=$'\n' line directive
    local -a out
    out=($("amc-dump" __complete "${COMP_WORDS[@]:1:COMP_CWORD}" 2>/dev/null))
    directive="${out[-1]#:}"
    unset 'out[-1]'
    COMPREPLY=()
    for line in "${out[@]}"; do COMPREPLY+=("${line%%$'\t'*}"); done
    if [[ ${#COMPREPLY[@]} -eq 0 ]]; then
        case "$directive" in
            1) COMPREPLY=($(compgen -f -- "${COMP_WORDS[COMP_CWORD]}")) ;;
            2) COMPREPLY=($(compgen -d -- "${COMP_WORDS[COMP_CWORD]}")) ;;
        esac
    fi
}
complete -o default -F _amc_dump_complete amc-dump
