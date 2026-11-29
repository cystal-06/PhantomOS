import http from 'k6/http';
import { check } from 'k6';

export const options = {
  vus: 20,
  duration: '5s',
};

export default function () {
  const res = http.get('http://127.0.0.1:8080/api/items');
  check(res, {
    'status is 200': (r) => r.status === 200,
  });
}
