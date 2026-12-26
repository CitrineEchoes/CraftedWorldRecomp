# The project's names (project.mk) as bash variables: `. tools/project.sh`
while IFS= read -r line; do
    case $line in APP_*=*) ;; *) continue ;; esac
    name=${line%%=*}; value=${line#*=}
    name=${name%% *}; value=${value# }; value=${value%$'\r'}
    export "$name=$value"
done < "$(dirname "${BASH_SOURCE[0]}")/../project.mk"
