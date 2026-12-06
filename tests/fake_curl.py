#!/usr/bin/env python3
"""A stand-in for curl in mellagui-server's assistant tests: `fake_curl.py -q -K CONFIG`.

Reads the config file the way curl would (url, header, data-binary = "@FILE"), appends one JSON line to $FAKE_CURL_LOG
({"argv": [...], "url": ..., "key": the x-api-key header, "body": the request's JSON}) and answers like the API:
  FAKE_CURL_MODE=ok (default)  an answer; FAKE_CURL_TEXT is its text
  FAKE_CURL_MODE=error         a 401 error body
  FAKE_CURL_MODE=down          curl's own message and exit code 6
  FAKE_CURL_MODE=slow          sleeps 30 s first (the test stops it)
"""
import json, os, re, sys, time

argv = sys.argv[1:]
cfg = argv[argv.index('-K') + 1] if '-K' in argv else None
if not cfg:
    print('curl: no config', file=sys.stderr)
    sys.exit(2)
text = open(cfg).read()
url = (re.search(r'^url = "(.*)"$', text, re.M) or [None, ''])[1]
key = (re.search(r'^header = "x-api-key: (.*)"$', text, re.M) or [None, ''])[1]
path = (re.search(r'^data-binary = "@(.*)"$', text, re.M) or [None, ''])[1]
body = open(path).read() if path else ''
mode = os.environ.get('FAKE_CURL_MODE', 'ok')
log = os.environ.get('FAKE_CURL_LOG')
if log:
    with open(log, 'a') as f:
        f.write(json.dumps({'argv': argv, 'url': url, 'key': key, 'body': body, 'cfg_mode': oct(os.stat(cfg).st_mode & 0o777),
                            'body_mode': oct(os.stat(path).st_mode & 0o777) if path else ''}) + '\n')
if mode == 'down':
    print('curl: (6) Could not resolve host: api.anthropic.com')
    sys.exit(6)
if mode == 'slow':
    time.sleep(30)
if mode == 'error':
    print(json.dumps({'type': 'error', 'error': {'type': 'authentication_error', 'message': 'invalid x-api-key'}}))
    sys.exit(0)
print(json.dumps({'id': 'msg_1', 'type': 'message', 'role': 'assistant',
                  'content': [{'type': 'text', 'text': os.environ.get('FAKE_CURL_TEXT', 'Somebody is guessing passwords.\nIt is worth a look.')}]}))
