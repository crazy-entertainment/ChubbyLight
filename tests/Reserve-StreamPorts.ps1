# Packaged services start a host even before the first stream. Two tests sharing
# Sunshine's loopback ports can send the viewer to the wrong test host.
$created = $false
$guard = [Threading.Mutex]::new($false, 'Local\ChubbyLight.StreamTest', [ref]$created)
if (!$created) {
    $guard.Dispose()
    throw 'Another test is using the streaming ports. Run these tests one at a time.'
}
return $guard
