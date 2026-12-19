#!/bin/sh
# 生成三组不同大小的 HTTP 首部测试样本（CRLF 行结尾）

# 小样本：约 8 行
printf 'GET /index.html HTTP/1.1\r\nHost: www.example.com\r\nUser-Agent: Mozilla/5.0\r\nAccept: text/html\r\nReferer: http://www.example.com/\r\nConnection: keep-alive\r\nContent-Length: 0\r\nX-Requested-With: XMLHttpRequest\r\n\r\n' > http_small.txt

# 中样本：约 24 行
printf 'GET /search?q=hyperscan HTTP/1.1\r\nHost: www.google.com\r\nUser-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/120.0.0.0 Safari/537.36\r\nAccept: text/html,application/xhtml+xml,*/*;q=0.8\r\nAccept-Language: en-US,en;q=0.9\r\nAccept-Encoding: gzip, deflate, br\r\nReferer: https://www.google.com/\r\nConnection: keep-alive\r\nUpgrade-Insecure-Requests: 1\r\nCache-Control: max-age=0\r\nSec-Fetch-Dest: document\r\nSec-Fetch-Mode: navigate\r\nSec-Fetch-Site: none\r\nSec-Fetch-User: ?1\r\nCookie: NID=511; SIDCC=xyz\r\nX-Requested-With: XMLHttpRequest\r\nX-Online-Host: www.google.com\r\nTransfer-Encoding: chunked\r\nContent-Encoding: gzip\r\nContent-Type: text/html\r\nContent-Length: 12345\r\nDNT: 1\r\n\r\n' > http_med.txt

# 大样本：请求行 + 14 个已知字段 + 40 个 padding 头
{
  printf 'GET /big HTTP/1.1\r\n'
  printf 'Host: www.large.example.com\r\n'
  printf 'User-Agent: Mozilla/5.0 (large)\r\n'
  printf 'Content-Type: text/plain\r\n'
  printf 'Content-Length: 100000\r\n'
  printf 'Referer: http://www.large.example.com/\r\n'
  printf 'Server: nginx/1.24\r\n'
  printf 'Cookie: a=b; c=d\r\n'
  printf 'Connection: keep-alive\r\n'
  printf 'X-Requested-With: XMLHttpRequest\r\n'
  printf 'Transfer-Encoding: chunked\r\n'
  printf 'Content-Encoding: gzip\r\n'
  printf 'X-Online-Host: www.large.example.com\r\n'
  i=1
  while [ "$i" -le 40 ]; do
    printf 'X-Padding-%03d: value-%03d\r\n' "$i" "$i"
    i=$((i + 1))
  done
  printf '\r\n'
} > http_large.txt

echo "samples generated:"
wc -c http_small.txt http_med.txt http_large.txt
