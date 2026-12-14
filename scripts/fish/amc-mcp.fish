# fish completion for amc-mcp: the program answers (`amc-mcp __complete <words>`).
function __amc_mcp_complete
    set -l words (commandline -opc)[2..-1] (commandline -ct)
    set -l out ("amc-mcp" __complete $words 2>/dev/null)
    set -l directive (string replace ':' '' -- $out[-1])
    set -e out[-1]
    if test (count $out) -gt 0
        printf '%s\n' $out
    else if test "$directive" = 1
        __fish_complete_path (commandline -ct)
    else if test "$directive" = 2
        __fish_complete_directories (commandline -ct)
    end
end
complete -c amc-mcp -f -a '(__amc_mcp_complete)'
