{{- define "idr-inference.name" -}}
{{- .Release.Name -}}
{{- end -}}
{{- define "idr-inference.selector" -}}
app.kubernetes.io/name: idr-inference
app.kubernetes.io/instance: {{ .Release.Name | quote }}
{{- end -}}
